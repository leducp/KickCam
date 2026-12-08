#include <algorithm>
#include <array>
#include <cassert>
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
        constexpr uint64_t LAST_LEGACY_BLOCK_ID = 0xFFFF;

        constexpr uint64_t RESEND_PACKETS_MAX = 64;

        constexpr uint64_t NANOSECONDS = 1'000'000'000;

        // Preamble, MAC header, FCS and inter-frame gap.
        constexpr uint64_t ETHERNET_FRAMING = 38;

        // The server latches GevTimestampValue from steady_clock.
        uint64_t leader_timestamp(Frame const& frame)
        {
            steady_clock::time_point stamp = frame.capture_timestamp;
            if (stamp == steady_clock::time_point{})
            {
                stamp = frame.host_timestamp;
            }
            return static_cast<uint64_t>(duration_cast<nanoseconds>(stamp.time_since_epoch()).count());
        }

        result<uint32_t> color_space(Frame const& frame)
        {
            auto image = jpeg::parse(frame.buffer.first(frame.size), jpeg::Scan::headers);
            if (not image)
            {
                return std::unexpected(image.error());
            }
            // The OBSBOT Meet SE can mark its first JPEG after STREAMON complete even when EOI is missing.
            auto data = frame.buffer.first(frame.size);
            while (not data.empty() and data.back() == 0)
            {
                data = data.first(data.size() - 1);
            }
            if (data.size() < 2 or data[data.size() - 2] != 0xFF or data.back() != 0xD9)
            {
                return make_unexpected(Errc::protocol_error);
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

    Transmitter::Transmitter(Socket socket, std::span<uint8_t const> bootstrap, uint32_t interface_index, uint16_t max_packet_size, std::size_t history,
                             uint64_t pace_rate)
        : socket_{std::move(socket)}
        , bootstrap_{bootstrap}
        , interface_index_{interface_index}
        , pace_rate_{pace_rate}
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
        // JPEG requires extended IDs regardless of channel settings [CR-313st].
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
        if (current_.held)
        {
            auto finished = send_due(current.to, current_, steady_clock::time_point::max());
            if (not finished)
            {
                return std::unexpected(finished.error());
            }
        }
        auto set = set_dont_fragment(current.dont_fragment);
        if (not set)
        {
            return std::unexpected(set.error());
        }

        // Legacy block IDs skip zero, reserved for test packets (GigE Vision 2.2, figure 24-3).
        if (not extended and next_block_ > LAST_LEGACY_BLOCK_ID)
        {
            next_block_ = 1;
        }
        Block block{};
        block.frame = frame;
        block.id = next_block_;
        block.data_per_packet = gvsp::data_per_packet(current.packet_size, extended);
        block.color_space = space;
        block.extended = extended;
        block.held = true;
        block.trailer = gvsp::trailer_id(frame.size, block.data_per_packet);
        block.due = steady_clock::now();
        block.delay = current.delay;
        ++next_block_;
        max_packets_ = std::max(max_packets_, block.trailer + 1);
        auto sent = send_due(current.to, block, block.due);
        if (not sent)
        {
            return std::unexpected(sent.error());
        }

        // A call can return only one buffer. Keep a second release for the next step.
        std::optional<std::span<uint8_t>> evicted;
        if (current_.held)
        {
            evicted = retire();
        }
        else if (current_.released)
        {
            evicted = current_.frame.buffer;
        }
        current_ = block;
        if (not evicted and current_.sent > current_.trailer)
        {
            evicted = retire();
        }
        return evicted;
    }

    result<std::optional<std::span<uint8_t>>> Transmitter::step()
    {
        if (not current_.held)
        {
            return std::nullopt;
        }
        auto sent = send_due(channel().to, current_, steady_clock::now());
        if (not sent)
        {
            return std::unexpected(sent.error());
        }
        if (current_.sent > current_.trailer)
        {
            return retire();
        }
        return std::nullopt;
    }

    Readiness Transmitter::current_readiness() const
    {
        if (not current_.held)
        {
            return {};
        }
        if (current_.sent > current_.trailer)
        {
            return {{}, steady_clock::time_point::min()};
        }
        return {{}, current_.due};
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
        current_.released = current_.released or current_.held;
        current_.held = false;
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
        if (current_.released)
        {
            current_.released = false;
            return current_.frame.buffer;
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
        Block const* found = nullptr;
        auto const wanted = [&](Block const& block)
        {
            return block.held and block.id == block_id and block.extended == extended;
        };
        if (wanted(current_))
        {
            found = &current_;
        }
        for (Block const& block : history_)
        {
            if (wanted(block))
            {
                found = &block;
            }
        }
        if (found != nullptr)
        {
            uint64_t const end = std::min<uint64_t>({last, found->sent - uint64_t{1}, first + RESEND_PACKETS_MAX - 1});
            for (uint64_t id = first; id <= end; ++id)
            {
                std::ignore = send_packet(current.to, *found, static_cast<uint32_t>(id), true);
            }
            return;
        }

        uint64_t const end = first + std::min<uint64_t>({last - first, std::max(max_packets_, 1u) - 1, RESEND_PACKETS_MAX - 1});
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

    result<std::size_t> Transmitter::send_packet(Endpoint const& to, Block const& block, uint32_t packet_id, bool resent)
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
        if (packet_id == 0)
        {
            header.format = gvsp::Format::leader;
        }
        if (packet_id == block.trailer)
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
            leader.timestamp = leader_timestamp(frame);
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
                .timestamp = leader_timestamp(frame),
                .pixel_format = frame.pixel_format,
                .width = frame.width,
                .height = frame.height,
                .offset_x = frame.offset_x,
                .offset_y = frame.offset_y,
                .padding_x = frame.padding_x,
                .padding_y = frame.padding_y,
            });
        }
        else if (packet_id == block.trailer)
        {
            data = gvsp::encode_trailer(body, payload_type, frame.height);
        }
        else
        {
            std::size_t const offset = (packet_id - std::size_t{1}) * block.data_per_packet;
            data = frame.buffer.subspan(offset, std::min(block.data_per_packet, frame.size - offset));
        }
        auto sent = socket_.send(to, encoded, data);
        if (not sent)
        {
            return std::unexpected(sent.error());
        }
        return encoded.size() + data.size();
    }

    result<void> Transmitter::send_due(Endpoint const& to, Block& block, steady_clock::time_point now)
    {
        while (block.sent <= block.trailer and block.due <= now)
        {
            auto sent = send_packet(to, block, block.sent, false);
            if (not sent)
            {
                block.sent = block.trailer + 1;
                return std::unexpected(sent.error());
            }
            ++block.sent;
            if (block.delay > nanoseconds{0})
            {
                block.due += block.delay;
            }
            else if (pace_rate_ > 0)
            {
                uint64_t const wire = *sent + gvsp::IP_UDP_HEADERS + ETHERNET_FRAMING;
                block.due += nanoseconds{wire * NANOSECONDS / pace_rate_};
            }
        }
        return {};
    }

    std::optional<std::span<uint8_t>> Transmitter::retire()
    {
        current_.held = false;
        if (history_.empty())
        {
            return current_.frame.buffer;
        }
        Block& slot = history_[next_slot_];
        std::optional<std::span<uint8_t>> evicted;
        if (slot.held or slot.released)
        {
            evicted = slot.frame.buffer;
        }
        slot = current_;
        slot.held = true;
        next_slot_ = (next_slot_ + 1) % history_.size();
        return evicted;
    }

    Readiness readiness(Sender const& sender)
    {
        return sender.current_readiness();
    }
}
