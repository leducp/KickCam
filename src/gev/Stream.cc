#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <optional>
#include <tuple>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/bytes.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Stream.h"
#include "gev/Bootstrap.h"
#include "gev/Gvcp.h"
#include "gev/Gvsp.h"
#include "gev/Socket.h"

namespace kickcam::gev
{
    namespace
    {
        // Every IPv4 path carries 576-byte datagrams.
        constexpr uint16_t MIN_PACKET_SIZE = 576;

        // Frames being received at once: enough for a new frame to start while the previous one ends.
        constexpr std::size_t MAX_OPEN_FRAMES = 4;

        // A packet of a block up to this many ids behind the last finished one is late, not a new frame.
        constexpr int64_t LATE_WINDOW = 100;

        enum PacketState : uint8_t
        {
            UNSEEN,
            RECEIVED,
            MISSING,   // a later packet arrived first
            REQUESTED, // asked for with PACKETRESEND
        };

        // Frame in progress, in a buffer the caller queued.
        struct Assembly
        {
            Frame frame{};
            std::vector<uint8_t> received; // a PacketState per packet id
            std::vector<steady_clock::time_point> since; // when a missing packet was noticed or last asked for
            std::size_t data_per_packet{0};
            std::optional<uint32_t> trailer;
            uint32_t next_expected{0}; // lowest id that no later packet has overtaken yet
            std::size_t requested{0};  // packets asked for so far
            uint64_t order{0};
            steady_clock::time_point last_packet;
            bool open{false};
            bool cut{false};
            bool failed{false};
            bool resend_closed{false}; // the budget is spent, or the device said the data is gone
        };

        class StreamChannel final : public Stream
        {
        public:
            StreamChannel(Device& device, Socket socket, StreamOptions const& options)
                : device_{device}
                , socket_{std::move(socket)}
                , frame_timeout_{options.frame_timeout}
                , resend_delay_{options.resend_delay}
                , resend_timeout_{options.resend_timeout}
                , resend_budget_{options.resend_budget}
                , resend_{options.resend}
                , datagram_(UINT16_MAX)
            {
                free_buffers_.reserve(64);
                ready_.reserve(2 * MAX_OPEN_FRAMES);
            }

            ~StreamChannel() override
            {
                if (open_)
                {
                    std::ignore = close();
                }
            }

            std::expected<void, std::error_code> configure(StreamOptions const& options)
            {
                // Port 0 first: the channel takes no new destination while open [R-561ca].
                auto done = write32(bootstrap::SCP, 0);
                if (done and options.packet_size != 0)
                {
                    done = write32(bootstrap::SCPS, bootstrap::SCPS_DO_NOT_FRAGMENT | options.packet_size);
                }
                if (done)
                {
                    done = write32(bootstrap::SCDA, load<std::endian::big, uint32_t>(device_.local_address().bytes.data()));
                }
                if (done)
                {
                    done = write32(bootstrap::SCP, socket_.port());
                }
                if (not done)
                {
                    return done;
                }
                open_ = true;
                auto size = read32(bootstrap::SCPS);
                if (not size)
                {
                    return std::unexpected(size.error());
                }
                packet_size_ = static_cast<uint16_t>(*size & bootstrap::SCPS_SIZE);
                read_tick_frequency();
                auto capability = read32(bootstrap::GVCP_CAPABILITY);
                if (not capability or (*capability & bootstrap::CAPABILITY_PACKETRESEND) == 0)
                {
                    resend_ = false;
                }
                return open_firewall();
            }

            std::expected<uint16_t, std::error_code> negotiate_packet_size(uint16_t max) override
            {
                uint16_t best = 0;
                uint32_t low = MIN_PACKET_SIZE;
                uint32_t high = max;
                while (low <= high)
                {
                    uint32_t const size = (low + high) / 2 / 4 * 4;
                    auto reached = test_packet(static_cast<uint16_t>(size));
                    if (not reached)
                    {
                        return std::unexpected(reached.error());
                    }
                    if (*reached != 0)
                    {
                        best = *reached;
                        low = size + 4;
                    }
                    else
                    {
                        high = size - 4;
                    }
                }
                if (best == 0)
                {
                    return make_unexpected(Errc::timeout);
                }
                auto kept = write32(bootstrap::SCPS, bootstrap::SCPS_DO_NOT_FRAGMENT | best);
                if (not kept)
                {
                    return std::unexpected(kept.error());
                }
                packet_size_ = best;
                return best;
            }

            void queue(std::span<uint8_t> buffer) override
            {
                free_buffers_.push_back(buffer);
            }

            std::expected<Frame, std::error_code> wait(nanoseconds timeout) override
            {
                auto const deadline = steady_clock::now() + timeout;
                while (true)
                {
                    auto const now = steady_clock::now();
                    expire(now);
                    if (now >= next_resend_scan_)
                    {
                        request_resends(now);
                    }
                    if (not ready_.empty())
                    {
                        Frame const frame = ready_.front();
                        ready_.erase(ready_.begin());
                        return frame;
                    }
                    auto received = socket_.receive(datagram_, std::min({deadline, next_expiry(deadline), next_resend_scan_}));
                    if (not received)
                    {
                        if (received.error() != Errc::timeout)
                        {
                            return std::unexpected(received.error());
                        }
                        if (steady_clock::now() >= deadline)
                        {
                            return make_unexpected(Errc::timeout);
                        }
                        continue;
                    }
                    if (received->from.address == device_.endpoint().address)
                    {
                        handle(std::span{datagram_}.first(received->size));
                    }
                }
            }

            std::expected<void, std::error_code> close() override
            {
                open_ = false;
                return write32(bootstrap::SCP, 0);
            }

        private:
            void handle(std::span<uint8_t const> datagram)
            {
                auto packet = gvsp::decode(datagram);
                if (not packet or packet->block_id == 0) // block 0 is the test packet
                {
                    return;
                }
                bool const error = (packet->status & gvsp::ERROR_STATUS) != 0;
                Assembly* assembly = find(packet->block_id);
                if (assembly == nullptr)
                {
                    if (error or late(*packet))
                    {
                        return;
                    }
                    assembly = start(*packet);
                    if (assembly == nullptr)
                    {
                        return;
                    }
                }
                auto const now = steady_clock::now();
                assembly->last_packet = now;
                if (error)
                {
                    // An error packet carries no data: it answers a PACKETRESEND, or reports a failure.
                    if (packet->status == gvsp::PACKET_UNAVAILABLE or packet->status == gvsp::PACKET_REMOVED_FROM_MEMORY
                        or packet->status == gvsp::PACKET_AND_PREVIOUS_REMOVED_FROM_MEMORY)
                    {
                        assembly->resend_closed = true;
                    }
                    else
                    {
                        assembly->failed = true;
                    }
                    return;
                }
                switch (packet->format)
                {
                    case gvsp::Format::leader:
                    {
                        take_leader(*assembly, packet->data);
                        break;
                    }
                    case gvsp::Format::payload:
                    {
                        place(*assembly, packet->packet_id, packet->data);
                        break;
                    }
                    case gvsp::Format::trailer:
                    {
                        assembly->trailer = packet->packet_id;
                        break;
                    }
                    default:
                    {
                        // H.264, multi-part, GenDC and all-in packets: not placed yet.
                        assembly->failed = true;
                        break;
                    }
                }
                if (packet->packet_id < assembly->received.size())
                {
                    notice_missing(*assembly, packet->packet_id, now);
                    assembly->received[packet->packet_id] = RECEIVED;
                }
                else
                {
                    assembly->cut = true;
                }
                if (assembly->trailer and complete(*assembly))
                {
                    finish(*assembly);
                }
            }

            Assembly* find(uint64_t block_id)
            {
                for (auto& assembly : assemblies_)
                {
                    if (assembly.open and assembly.frame.block_id == block_id)
                    {
                        return &assembly;
                    }
                }
                return nullptr;
            }

            // 16-bit block ids wrap from 65535 to 1, so their order comes from a signed 16-bit difference.
            bool late(gvsp::Packet const& packet) const
            {
                if (not last_finished_)
                {
                    return false;
                }
                int64_t difference = static_cast<int64_t>(packet.block_id - *last_finished_);
                if (not packet.extended)
                {
                    difference = static_cast<int16_t>(static_cast<uint16_t>(packet.block_id - *last_finished_));
                }
                return difference <= 0 and difference > -LATE_WINDOW;
            }

            // Returns nullptr when no buffer is queued: the frame's packets are dropped.
            Assembly* start(gvsp::Packet const& packet)
            {
                if (free_buffers_.empty())
                {
                    return nullptr;
                }
                auto slot = std::ranges::find(assemblies_, false, &Assembly::open);
                if (slot == assemblies_.end())
                {
                    finish(oldest());
                    slot = std::ranges::find(assemblies_, false, &Assembly::open);
                }
                extended_ids_ = packet.extended;
                std::size_t header = gvsp::LEGACY_HEADER_SIZE;
                if (packet.extended)
                {
                    header = gvsp::EXTENDED_HEADER_SIZE;
                }
                Assembly& assembly = *slot;
                assembly.frame = Frame{};
                assembly.frame.buffer = free_buffers_.back();
                assembly.frame.block_id = packet.block_id;
                free_buffers_.pop_back();
                assembly.data_per_packet = packet_size_ - gvsp::IP_UDP_HEADERS - header;
                // Leader, payload packets, trailer.
                assembly.received.assign(assembly.frame.buffer.size() / assembly.data_per_packet + 3, UNSEEN);
                assembly.since.resize(assembly.received.size());
                assembly.trailer.reset();
                assembly.next_expected = 0;
                assembly.requested = 0;
                assembly.resend_closed = false;
                assembly.order = next_order_++;
                assembly.open = true;
                assembly.cut = false;
                assembly.failed = false;
                return &assembly;
            }

            void take_leader(Assembly& assembly, std::span<uint8_t const> data)
            {
                auto leader = gvsp::decode_leader(data);
                if (not leader)
                {
                    assembly.failed = true;
                    return;
                }
                Frame& frame = assembly.frame;
                frame.pixel_format = leader->pixel_format;
                frame.width = leader->width;
                frame.height = leader->height;
                frame.offset_x = leader->offset_x;
                frame.offset_y = leader->offset_y;
                frame.padding_x = leader->padding_x;
                frame.padding_y = leader->padding_y;
                frame.device_timestamp = to_nanoseconds(leader->timestamp);
            }

            // Payload packet n carries the bytes from (n - 1) times the payload of a full packet.
            void place(Assembly& assembly, uint32_t packet_id, std::span<uint8_t const> data)
            {
                std::span<uint8_t> const buffer = assembly.frame.buffer;
                std::size_t const offset = (packet_id - std::size_t{1}) * assembly.data_per_packet;
                if (packet_id == 0 or offset >= buffer.size())
                {
                    assembly.cut = true;
                    return;
                }
                std::size_t const length = std::min(data.size(), buffer.size() - offset);
                std::memcpy(buffer.data() + offset, data.data(), length);
                if (length < data.size())
                {
                    assembly.cut = true;
                }
                assembly.frame.size = std::max(assembly.frame.size, offset + length);
            }

            bool complete(Assembly const& assembly) const
            {
                std::size_t const last = std::min<std::size_t>(*assembly.trailer, assembly.received.size() - 1);
                return std::all_of(assembly.received.begin(), assembly.received.begin() + static_cast<std::ptrdiff_t>(last) + 1,
                                   [](uint8_t state) { return state == RECEIVED; });
            }

            // Packets the device sent before packet_id and that have not arrived yet are missing, or reordered.
            void notice_missing(Assembly& assembly, uint32_t packet_id, steady_clock::time_point now)
            {
                if (packet_id < assembly.next_expected)
                {
                    return;
                }
                for (uint32_t id = assembly.next_expected; id < packet_id; ++id)
                {
                    if (assembly.received[id] == UNSEEN)
                    {
                        assembly.received[id] = MISSING;
                        assembly.since[id] = now;
                    }
                }
                if (packet_id > assembly.next_expected)
                {
                    next_resend_scan_ = std::min(next_resend_scan_, now + resend_delay_);
                }
                assembly.next_expected = packet_id + 1;
            }

            // Asks for each run of missing packets whose delay passed, and schedules the next scan.
            void request_resends(steady_clock::time_point now)
            {
                next_resend_scan_ = steady_clock::time_point::max();
                if (not resend_)
                {
                    return;
                }
                for (auto& assembly : assemblies_)
                {
                    if (not assembly.open or assembly.resend_closed)
                    {
                        continue;
                    }
                    std::optional<uint32_t> run;
                    uint32_t const end = std::min<uint32_t>(assembly.next_expected, static_cast<uint32_t>(assembly.received.size()));
                    for (uint32_t id = 0; id <= end; ++id)
                    {
                        bool due = false;
                        if (id < end and (assembly.received[id] == MISSING or assembly.received[id] == REQUESTED))
                        {
                            nanoseconds wait = resend_delay_;
                            if (assembly.received[id] == REQUESTED)
                            {
                                wait = resend_timeout_;
                            }
                            due = now - assembly.since[id] >= wait;
                            if (not due)
                            {
                                next_resend_scan_ = std::min(next_resend_scan_, assembly.since[id] + wait);
                            }
                        }
                        if (due and not run)
                        {
                            run = id;
                        }
                        if (not due and run)
                        {
                            request(assembly, *run, id - 1, now);
                            run.reset();
                        }
                    }
                }
            }

            void request(Assembly& assembly, uint32_t first, uint32_t last, steady_clock::time_point now)
            {
                std::size_t const count = last - first + 1;
                auto const budget = static_cast<std::size_t>(resend_budget_ * static_cast<double>(assembly.received.size()));
                if (assembly.requested + count > budget)
                {
                    assembly.resend_closed = true;
                    return;
                }
                assembly.requested += count;
                for (uint32_t id = first; id <= last; ++id)
                {
                    assembly.received[id] = REQUESTED;
                    assembly.since[id] = now;
                }
                next_resend_scan_ = std::min(next_resend_scan_, now + resend_timeout_);

                // Payload: channel index, 16-bit block id (0 with extended ids), first and last packet ids,
                // then the 64-bit block id with extended ids.
                std::array<uint8_t, 20> payload{};
                std::size_t size = 12;
                uint8_t flags = 0;
                if (extended_ids_)
                {
                    flags = gvcp::EXTENDED_IDS;
                    store<std::endian::big, uint64_t>(&payload[12], assembly.frame.block_id);
                    size = 20;
                }
                else
                {
                    store<std::endian::big, uint16_t>(&payload[2], static_cast<uint16_t>(assembly.frame.block_id));
                }
                store<std::endian::big, uint32_t>(&payload[4], first);
                store<std::endian::big, uint32_t>(&payload[8], last);
                ++resend_id_;
                if (resend_id_ == 0)
                {
                    resend_id_ = 1;
                }
                gvcp::Packet packet;
                std::ignore = socket_.send(device_.endpoint(), gvcp::encode(packet, flags, gvcp::Command::packet_resend, resend_id_, std::span{payload}.first(size)));
            }

            Assembly& oldest()
            {
                Assembly* first = nullptr;
                for (auto& assembly : assemblies_)
                {
                    if (assembly.open and (first == nullptr or assembly.order < first->order))
                    {
                        first = &assembly;
                    }
                }
                return *first;
            }

            // Frames come back in the order they started: finishing one finishes the older ones first, with what
            // they received.
            void finish(Assembly& assembly)
            {
                while (oldest().order != assembly.order)
                {
                    close_assembly(oldest());
                }
                close_assembly(assembly);
            }

            void close_assembly(Assembly& assembly)
            {
                Frame& frame = assembly.frame;
                frame.status = FrameStatus::missing_packets;
                if (assembly.trailer and complete(assembly))
                {
                    frame.status = FrameStatus::complete;
                }
                if (assembly.cut)
                {
                    frame.status = FrameStatus::too_large;
                }
                if (assembly.failed)
                {
                    frame.status = FrameStatus::aborted;
                }
                frame.host_timestamp = steady_clock::now();
                ready_.push_back(frame);
                last_finished_ = frame.block_id;
                assembly.open = false;
            }

            void expire(steady_clock::time_point now)
            {
                for (auto& assembly : assemblies_)
                {
                    if (assembly.open and now - assembly.last_packet >= frame_timeout_)
                    {
                        finish(assembly);
                    }
                }
            }

            steady_clock::time_point next_expiry(steady_clock::time_point deadline) const
            {
                steady_clock::time_point next = deadline;
                for (auto const& assembly : assemblies_)
                {
                    if (assembly.open)
                    {
                        next = std::min(next, assembly.last_packet + frame_timeout_);
                    }
                }
                return next;
            }

            void read_tick_frequency()
            {
                auto high = read32(bootstrap::TIMESTAMP_TICK_FREQUENCY_HIGH);
                auto low = read32(bootstrap::TIMESTAMP_TICK_FREQUENCY_LOW);
                if (high and low)
                {
                    tick_frequency_ = (uint64_t{*high} << 32) | *low;
                }
            }

            // Ticks of the device's timestamp counter, without overflowing for a 64-bit tick count.
            nanoseconds to_nanoseconds(uint64_t ticks) const
            {
                if (tick_frequency_ == 0)
                {
                    return nanoseconds{0};
                }
                uint64_t const seconds = ticks / tick_frequency_;
                uint64_t const rest = ticks % tick_frequency_;
                return nanoseconds{static_cast<int64_t>(seconds * 1'000'000'000 + rest * 1'000'000'000 / tick_frequency_)};
            }

            std::expected<uint32_t, std::error_code> read32(uint32_t address)
            {
                std::array<uint8_t, 4> bytes{};
                auto done = device_.read(address, bytes);
                if (not done)
                {
                    return std::unexpected(done.error());
                }
                return load<std::endian::big, uint32_t>(bytes.data());
            }

            std::expected<void, std::error_code> write32(uint32_t address, uint32_t value)
            {
                std::array<uint8_t, 4> bytes{};
                store<std::endian::big, uint32_t>(bytes.data(), value);
                return device_.write(address, bytes);
            }

            // A packet from the host to the device's stream source port lets the device's packets through a
            // stateful firewall (GigE Vision 11.11). Devices without SCSP need none.
            std::expected<void, std::error_code> open_firewall()
            {
                auto capability = read32(bootstrap::STREAMING_CAPABILITY);
                if (not capability or (*capability & bootstrap::STREAMING_SCSP) == 0)
                {
                    return {};
                }
                auto source = read32(bootstrap::SCSP);
                if (not source)
                {
                    return std::unexpected(source.error());
                }
                uint16_t const port = static_cast<uint16_t>(*source & 0xFFFF);
                if (port == 0)
                {
                    return {};
                }
                std::array<uint8_t, 4> const knock{};
                Endpoint const& device = device_.endpoint();
                return socket_.send({device.address, port, device.interface_index}, knock);
            }

            // Returns the size the device sent at, or 0 when its test packet did not arrive.
            std::expected<uint16_t, std::error_code> test_packet(uint16_t size)
            {
                auto set = write32(bootstrap::SCPS, bootstrap::SCPS_DO_NOT_FRAGMENT | size);
                if (not set)
                {
                    return std::unexpected(set.error());
                }
                // The device rounds the size to what it supports.
                auto rounded = read32(bootstrap::SCPS);
                if (not rounded)
                {
                    return std::unexpected(rounded.error());
                }
                uint16_t const actual = static_cast<uint16_t>(*rounded & bootstrap::SCPS_SIZE);
                auto fired = write32(bootstrap::SCPS, bootstrap::SCPS_FIRE_TEST_PACKET | bootstrap::SCPS_DO_NOT_FRAGMENT | actual);
                if (not fired)
                {
                    return std::unexpected(fired.error());
                }
                // A test packet of an earlier size may still arrive: only one of this size counts.
                auto const deadline = steady_clock::now() + 30ms;
                while (true)
                {
                    auto received = socket_.receive(datagram_, deadline);
                    if (not received)
                    {
                        if (received.error() == Errc::timeout)
                        {
                            return uint16_t{0};
                        }
                        return std::unexpected(received.error());
                    }
                    if (received->size + gvsp::IP_UDP_HEADERS == actual)
                    {
                        return actual;
                    }
                }
            }

            Device& device_;
            Socket socket_;
            nanoseconds frame_timeout_;
            nanoseconds resend_delay_;
            nanoseconds resend_timeout_;
            double resend_budget_;
            bool resend_;
            std::vector<uint8_t> datagram_; // one packet
            std::vector<std::span<uint8_t>> free_buffers_;
            std::array<Assembly, MAX_OPEN_FRAMES> assemblies_;
            std::vector<Frame> ready_; // finished, oldest first
            std::optional<uint64_t> last_finished_;
            uint64_t next_order_{0};
            uint64_t tick_frequency_{0};
            steady_clock::time_point next_resend_scan_{steady_clock::time_point::max()};
            uint16_t resend_id_{0};
            uint16_t packet_size_{0};
            bool extended_ids_{false};
            bool open_{false};
        };
    }

    std::expected<std::unique_ptr<Stream>, std::error_code> Stream::open(Device& device, StreamOptions options)
    {
        assert(device.has_control());
        auto socket = Socket::open(0);
        if (not socket)
        {
            return std::unexpected(socket.error());
        }
        auto sized = socket->set_receive_buffer(options.receive_buffer);
        if (not sized)
        {
            return std::unexpected(sized.error());
        }
        auto stream = std::make_unique<StreamChannel>(device, std::move(*socket), options);
        auto configured = stream->configure(options);
        if (not configured)
        {
            return std::unexpected(configured.error());
        }
        return stream;
    }
}
