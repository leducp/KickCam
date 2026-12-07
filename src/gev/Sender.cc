#include <algorithm>
#include <array>
#include <cassert>
#include <thread>
#include <tuple>

#include "kickcam/Error.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/bytes.h"
#include "gev/Bootstrap.h"
#include "gev/Gvsp.h"
#include "gev/Jpeg.h"
#include "gev/Transmitter.h"

namespace kickcam::gev
{
    namespace
    {
        constexpr nanoseconds PACING_SLICE = 100us;

        constexpr uint64_t LAST_LEGACY_BLOCK_ID = 0xFFFF;

        constexpr uint64_t NANOSECONDS = 1'000'000'000;

        result<uint32_t> color_space(Frame const& frame)
        {
            auto image = jpeg::parse(frame.buffer.first(frame.size), jpeg::Scan::headers);
            if (not image)
            {
                return std::unexpected(image.error());
            }
            if (image->components == 1)
            {
                return gvsp::ENUMCS_GREYSCALE;
            }
            if (image->components == 3)
            {
                return gvsp::ENUMCS_SYCC;
            }
            return make_unexpected(Errc::not_implemented);
        }
    }

    Transmitter::Transmitter(Socket socket, std::span<uint8_t const> bootstrap, uint32_t interface_index, uint16_t max_packet_size, std::size_t history)
        : socket_{std::move(socket)}
        , bootstrap_{bootstrap}
        , interface_index_{interface_index}
        , history_(history)
        , test_data_(max_packet_size - gvsp::IP_UDP_HEADERS)
    {
    }

    result<std::optional<std::span<uint8_t>>> Transmitter::send(Frame const& frame)
    {
        assert(frame.size <= frame.buffer.size());
        Channel const current = channel();
        if (current.to.port == 0)
        {
            return frame.buffer;
        }
        // Extended ids for JPEG whatever the channel configuration [CR-313st].
        bool extended = current.extended;
        uint32_t space = 0;
        if (frame.pixel_format == pfnc::JPEG)
        {
            auto found = color_space(frame);
            if (not found)
            {
                return std::unexpected(found.error());
            }
            space = *found;
            extended = true;
        }
        auto set = set_dont_fragment(current.dont_fragment);
        if (not set)
        {
            return std::unexpected(set.error());
        }

        Block const block{frame, next_block_, gvsp::data_per_packet(current.packet_size, extended), space, extended, true, false};
        ++next_block_;
        // Legacy block ids skip 0, the test packet's.
        if (not extended and next_block_ > LAST_LEGACY_BLOCK_ID)
        {
            next_block_ = 1;
        }

        uint32_t const trailer = gvsp::trailer_id(block.frame.size, block.data_per_packet);
        max_packets_ = std::max(max_packets_, trailer + 1);
        auto due = steady_clock::now();
        for (uint32_t id = 0; id <= trailer; ++id)
        {
            if (id > 0)
            {
                pace(due, current.delay);
            }
            auto sent = send_packet(current.to, block, id, false);
            if (not sent)
            {
                return std::unexpected(sent.error());
            }
        }

        if (history_.empty())
        {
            return frame.buffer;
        }
        Block& slot = history_[next_slot_];
        std::optional<std::span<uint8_t>> evicted;
        if (slot.held or slot.released)
        {
            evicted = slot.frame.buffer;
        }
        slot = block;
        next_slot_ = (next_slot_ + 1) % history_.size();
        return evicted;
    }

    uint16_t Transmitter::port() const
    {
        return socket_.port();
    }

    void Transmitter::open()
    {
        next_block_ = 1;
        max_packets_ = 0;
    }

    void Transmitter::forget()
    {
        for (Block& block : history_)
        {
            block.released = block.released or block.held;
            block.held = false;
        }
    }

    std::optional<std::span<uint8_t>> Transmitter::reclaim()
    {
        for (Block& block : history_)
        {
            if (block.released)
            {
                block.released = false;
                return block.frame.buffer;
            }
        }
        return std::nullopt;
    }

    void Transmitter::send_test_packet(uint16_t size)
    {
        assert(size >= gvsp::IP_UDP_HEADERS and size - gvsp::IP_UDP_HEADERS <= test_data_.size());
        Channel const current = channel();
        // Fails to send when the path MTU is smaller: the application then sees no test packet.
        if (set_dont_fragment(true))
        {
            std::ignore = socket_.send(current.to, std::span{test_data_}.first(size - gvsp::IP_UDP_HEADERS));
        }
    }

    void Transmitter::resend(gvcp::Resend const& request)
    {
        auto const [block_id, first, last, extended] = request;
        Channel const current = channel();
        if (current.to.port == 0 or first > last or not set_dont_fragment(current.dont_fragment))
        {
            return;
        }
        auto due = steady_clock::now();
        for (Block const& block : history_)
        {
            if (block.held and block.id == block_id and block.extended == extended)
            {
                uint64_t const end = std::min(last, gvsp::trailer_id(block.frame.size, block.data_per_packet));
                for (uint64_t id = first; id <= end; ++id)
                {
                    if (id > first)
                    {
                        pace(due, current.delay);
                    }
                    std::ignore = send_packet(current.to, block, static_cast<uint32_t>(id), true);
                }
                return;
            }
        }

        // No more answers than the largest block sent had packets, whatever range the request names.
        uint64_t const end = first + std::min(last - first, std::max(max_packets_, 1u) - 1);
        for (uint64_t id = first; id <= end; ++id)
        {
            gvsp::Packet unavailable{};
            unavailable.status = gvsp::PACKET_UNAVAILABLE;
            unavailable.block_id = block_id;
            unavailable.packet_id = static_cast<uint32_t>(id);
            unavailable.format = gvsp::Format::payload;
            unavailable.extended = extended;
            std::array<uint8_t, gvsp::EXTENDED_HEADER_SIZE> packet;
            std::ignore = socket_.send(current.to, gvsp::encode(packet, unavailable));
        }
    }

    Transmitter::Channel Transmitter::channel() const
    {
        using namespace bootstrap;
        auto const load32 = [this](uint32_t address)
        {
            return load<std::endian::big, uint32_t>(&bootstrap_[address]);
        };
        Channel current{};
        current.to.port = static_cast<uint16_t>(load32(SCP) & SCP_HOST_PORT);
        std::ranges::copy(bootstrap_.subspan(SCDA, 4), current.to.address.bytes.begin());
        current.to.interface_index = interface_index_;
        uint32_t const size = load32(SCPS);
        current.packet_size = static_cast<uint16_t>(size & SCPS_SIZE);
        current.dont_fragment = (size & SCPS_DO_NOT_FRAGMENT) != 0;
        current.delay = nanoseconds{load32(SCPD)};
        current.extended = (load32(STREAMING_CONFIGURATION) & STREAMING_EXTENDED_IDS) != 0;
        return current;
    }

    result<void> Transmitter::set_dont_fragment(bool enable)
    {
        if (dont_fragment_ == enable)
        {
            return {};
        }
        auto set = socket_.set_dont_fragment(enable);
        if (set)
        {
            dont_fragment_ = enable;
        }
        return set;
    }

    result<void> Transmitter::send_packet(Endpoint const& to, Block const& block, uint32_t packet_id, bool resent)
    {
        Frame const& frame = block.frame;
        gvsp::Packet header{};
        header.block_id = block.id;
        header.packet_id = packet_id;
        header.format = gvsp::Format::payload;
        header.extended = block.extended;
        if (resent and block.extended)
        {
            header.flag = gvsp::RESENT_FLAG;
        }
        if (resent and not block.extended)
        {
            header.status = gvsp::RESENT_STATUS;
        }
        uint32_t const trailer = gvsp::trailer_id(block.frame.size, block.data_per_packet);
        if (packet_id == 0)
        {
            header.format = gvsp::Format::leader;
        }
        if (packet_id == trailer)
        {
            header.format = gvsp::Format::trailer;
        }

        std::array<uint8_t, gvsp::EXTENDED_HEADER_SIZE + gvsp::IMAGE_LEADER_SIZE> packet;
        auto const encoded = gvsp::encode(packet, header);
        auto const body = std::span{packet}.subspan(encoded.size());
        uint16_t payload_type = gvsp::IMAGE;
        if (frame.pixel_format == pfnc::JPEG)
        {
            payload_type = gvsp::JPEG;
        }
        std::span<uint8_t const> data;
        if (packet_id == 0 and payload_type == gvsp::JPEG)
        {
            gvsp::Leader leader{};
            leader.payload_type = gvsp::JPEG;
            leader.timestamp = static_cast<uint64_t>(frame.device_timestamp.count());
            leader.payload_data_size = frame.size;
            leader.tick_frequency = NANOSECONDS;
            leader.data_format = block.color_space;
            leader.jpeg_flag = gvsp::JPEG_ENUMCS;
            data = gvsp::encode_leader(body, leader);
        }
        else if (packet_id == 0)
        {
            data = gvsp::encode_leader(body, {
                .payload_type = gvsp::IMAGE,
                .timestamp = static_cast<uint64_t>(frame.device_timestamp.count()),
                .pixel_format = frame.pixel_format,
                .width = frame.width,
                .height = frame.height,
                .offset_x = frame.offset_x,
                .offset_y = frame.offset_y,
                .padding_x = frame.padding_x,
                .padding_y = frame.padding_y,
            });
        }
        else if (packet_id == trailer)
        {
            data = gvsp::encode_trailer(body, payload_type, frame.height);
        }
        else
        {
            std::size_t const offset = (packet_id - std::size_t{1}) * block.data_per_packet;
            data = frame.buffer.subspan(offset, std::min(block.data_per_packet, frame.size - offset));
        }
        return socket_.send(to, encoded, data);
    }

    // Spaces packets by delay on average: sleeps only once the time owed reaches PACING_SLICE.
    void Transmitter::pace(steady_clock::time_point& due, nanoseconds delay) const
    {
        if (delay == nanoseconds{0})
        {
            return;
        }
        due += delay;
        if (due - steady_clock::now() >= PACING_SLICE)
        {
            std::this_thread::sleep_until(due);
        }
    }
}
