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

        // A packet size must leave data after IP, UDP and the larger GVSP header.
        constexpr std::size_t MAX_HEADERS = gvsp::IP_UDP_HEADERS + gvsp::EXTENDED_HEADER_SIZE;

        // Frames being received at once: enough for a new frame to start while the previous one ends.
        constexpr std::size_t MAX_OPEN_FRAMES = 4;

        // A packet of a block up to this many ids behind the last finished one is late, not a new frame.
        constexpr int64_t LATE_WINDOW = 100;

        // Past its deadline, wait takes only packets already queued, and at most that many: a steady flow cannot hold
        // the caller.
        constexpr int PACKETS_PAST_DEADLINE = 1024;

        // PACKETRESEND last packet id: up to and including the trailer.
        constexpr uint32_t UP_TO_TRAILER = 0xFFFFFFFF;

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
            std::size_t stride{0};         // data bytes of every payload packet but the last
            std::optional<uint32_t> trailer;
            uint32_t next_expected{0};     // lowest id that no later packet has overtaken yet
            uint32_t last_payload{0};      // highest payload packet id placed
            uint32_t short_payload{0};     // a payload packet shorter than the stride, so the last one
            std::size_t requested{0};      // packets asked for so far
            uint64_t order{0};
            steady_clock::time_point last_packet;
            bool extended{false};
            bool open{false};
            bool done{false};              // finished, returned once the older frames are
            bool tail_noticed{false};
            bool cut{false};
            bool failed{false};
            bool resend_closed{false};     // the budget is spent, or the device said the data is gone
        };

        steady_clock::time_point later(steady_clock::time_point from, nanoseconds delay)
        {
            if (delay > steady_clock::time_point::max() - from)
            {
                return steady_clock::time_point::max();
            }
            return from + delay;
        }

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

            result<void> configure(StreamOptions const& options)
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
                if ((*size & bootstrap::SCPS_SIZE) <= MAX_HEADERS)
                {
                    return make_unexpected(Errc::protocol_error);
                }
                packet_size_ = static_cast<uint16_t>(*size & bootstrap::SCPS_SIZE);

                auto high = read32(bootstrap::TIMESTAMP_TICK_FREQUENCY_HIGH);
                if (not high)
                {
                    return std::unexpected(high.error());
                }
                auto low = read32(bootstrap::TIMESTAMP_TICK_FREQUENCY_LOW);
                if (not low)
                {
                    return std::unexpected(low.error());
                }
                tick_frequency_ = (uint64_t{*high} << 32) | *low;

                auto capability = read32(bootstrap::GVCP_CAPABILITY);
                if (not capability)
                {
                    return std::unexpected(capability.error());
                }
                if ((*capability & bootstrap::CAPABILITY_PACKETRESEND) == 0)
                {
                    resend_ = false;
                }
                return open_firewall();
            }

            result<uint16_t> negotiate_packet_size(uint16_t max) override
            {
                auto previous = read32(bootstrap::SCPS);
                if (not previous)
                {
                    return std::unexpected(previous.error());
                }
                result<uint16_t> best{uint16_t{0}};
                uint32_t low = MIN_PACKET_SIZE;
                uint32_t high = max;
                while (best and low <= high)
                {
                    uint32_t const size = (low + high) / 2 / 4 * 4;
                    auto reached = test_packet(static_cast<uint16_t>(size));
                    if (not reached)
                    {
                        best = std::unexpected(reached.error());
                    }
                    else if (*reached != 0)
                    {
                        best = *reached;
                        low = size + 4;
                    }
                    else
                    {
                        high = size - 4;
                    }
                }
                if (best and *best == 0)
                {
                    best = make_unexpected(Errc::timeout);
                }
                if (best)
                {
                    auto kept = write32(bootstrap::SCPS, bootstrap::SCPS_DO_NOT_FRAGMENT | *best);
                    if (not kept)
                    {
                        best = std::unexpected(kept.error());
                    }
                }
                if (not best)
                {
                    // The device holds the last size tried.
                    auto restored = write32(bootstrap::SCPS, *previous & ~bootstrap::SCPS_FIRE_TEST_PACKET);
                    if (not restored)
                    {
                        return std::unexpected(restored.error());
                    }
                    return best;
                }
                packet_size_ = *best;
                stride_ = 0;
                statistics_.observed_stride = 0;
                reserve_tracking();
                return best;
            }

            void queue(std::span<uint8_t> buffer) override
            {
                free_buffers_.push_back(buffer);
                if (buffer.size() > largest_buffer_)
                {
                    largest_buffer_ = buffer.size();
                    reserve_tracking();
                }
            }

            result<Frame> wait(nanoseconds timeout) override
            {
                auto const deadline = later(steady_clock::now(), timeout);
                int past_deadline = 0;
                while (true)
                {
                    auto const now = steady_clock::now();
                    service(now);
                    if (not ready_.empty())
                    {
                        Frame const frame = ready_.front();
                        ready_.erase(ready_.begin());
                        return frame;
                    }
                    bool const expired = now >= deadline;
                    if (expired and past_deadline >= PACKETS_PAST_DEADLINE)
                    {
                        return make_unexpected(Errc::timeout);
                    }
                    auto received = socket_.receive(datagram_, next_wake(deadline));
                    if (not received)
                    {
                        if (received.error() != Errc::timeout)
                        {
                            return std::unexpected(received.error());
                        }
                        if (expired)
                        {
                            return make_unexpected(Errc::timeout);
                        }
                        continue;
                    }
                    if (received->from.address == device_.endpoint().address)
                    {
                        handle(std::span{datagram_}.first(received->size));
                    }
                    if (expired)
                    {
                        ++past_deadline;
                    }
                }
            }

            StreamStatistics statistics() const override
            {
                return statistics_;
            }

            result<void> close() override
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
                auto const now = steady_clock::now();
                Assembly* assembly = find(packet->block_id);
                if (assembly == nullptr)
                {
                    if (error or refused_ == packet->block_id)
                    {
                        return;
                    }
                    if (late(*packet))
                    {
                        // A leader sent for the first time: the device restarted its block ids, as at AcquisitionStart.
                        bool resent = (packet->status & gvsp::RESENT_STATUS) != 0;
                        if (packet->extended)
                        {
                            resent = (packet->flag & gvsp::RESENT_FLAG) != 0;
                        }
                        if (packet->format != gvsp::Format::leader or resent)
                        {
                            return;
                        }
                        restart();
                    }
                    for (auto& older : assemblies_)
                    {
                        if (older.open and not older.done)
                        {
                            notice_tail(older, now);
                        }
                    }
                    assembly = start(*packet);
                    if (assembly == nullptr)
                    {
                        return;
                    }
                }
                if (assembly->done)
                {
                    return;
                }
                assembly->last_packet = now;
                if (error)
                {
                    // An error packet carries no data: it answers a PACKETRESEND, or reports a failure.
                    uint16_t const status = packet->status;
                    if (status == gvsp::PACKET_UNAVAILABLE or status == gvsp::PACKET_REMOVED_FROM_MEMORY
                        or status == gvsp::PACKET_AND_PREVIOUS_REMOVED_FROM_MEMORY)
                    {
                        assembly->resend_closed = true;
                    }
                    else if (status != gvsp::PACKET_NOT_YET_AVAILABLE and status != gvsp::PACKET_TEMPORARILY_UNAVAILABLE)
                    {
                        assembly->failed = true;
                        finish(*assembly);
                    }
                    return;
                }
                uint32_t const id = packet->packet_id;
                std::size_t const packets = assembly->frame.buffer.size() / assembly->stride + 3;
                if (id >= assembly->received.size() and id < packets)
                {
                    // Payload packet 1 showed a stride smaller than the one the tracking was sized for.
                    assembly->received.resize(packets, UNSEEN);
                    assembly->since.resize(packets);
                }
                if (id < assembly->received.size())
                {
                    if (assembly->received[id] == RECEIVED)
                    {
                        return;
                    }
                    notice_missing(*assembly, id, now);
                    assembly->received[id] = RECEIVED;
                }
                else
                {
                    assembly->cut = true;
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
                        place(*assembly, id, packet->data);
                        break;
                    }
                    case gvsp::Format::trailer:
                    {
                        assembly->trailer = id;
                        if (assembly->short_payload != 0 and assembly->short_payload + 1 != id)
                        {
                            mismatch(*assembly);
                        }
                        break;
                    }
                    default:
                    {
                        // H.264, multi-part, GenDC and all-in packets: not placed yet.
                        assembly->failed = true;
                        break;
                    }
                }
                if (assembly->failed or (assembly->trailer and complete(*assembly)))
                {
                    finish(*assembly);
                }
            }

            // Finished frames waiting for their turn included.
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

            // Finishes the frames of the previous sequence and forgets its block ids.
            void restart()
            {
                for (auto& assembly : assemblies_)
                {
                    if (assembly.open and not assembly.done)
                    {
                        settle(assembly);
                    }
                }
                release();
                last_finished_.reset();
                refused_.reset();
            }

            // Returns nullptr when no buffer is queued: the block's packets are dropped, even once a buffer is.
            Assembly* start(gvsp::Packet const& packet)
            {
                if (free_buffers_.empty())
                {
                    refused_ = packet.block_id;
                    return nullptr;
                }
                auto slot = std::ranges::find(assemblies_, false, &Assembly::open);
                if (slot == assemblies_.end())
                {
                    finish(*oldest());
                    slot = std::ranges::find(assemblies_, false, &Assembly::open);
                }
                std::size_t header = gvsp::LEGACY_HEADER_SIZE;
                if (packet.extended)
                {
                    header = gvsp::EXTENDED_HEADER_SIZE;
                }
                std::size_t const expected = packet_size_ - gvsp::IP_UDP_HEADERS - header;
                statistics_.expected_stride = static_cast<uint32_t>(expected);
                Assembly& assembly = *slot;
                assembly.frame = Frame{};
                assembly.frame.buffer = free_buffers_.back();
                assembly.frame.block_id = packet.block_id;
                free_buffers_.pop_back();
                assembly.stride = expected;
                if (stride_ != 0)
                {
                    assembly.stride = stride_;
                }
                // Leader, payload packets, trailer.
                assembly.received.assign(assembly.frame.buffer.size() / assembly.stride + 3, UNSEEN);
                assembly.since.resize(assembly.received.size());
                assembly.trailer.reset();
                assembly.next_expected = 0;
                assembly.last_payload = 0;
                assembly.short_payload = 0;
                assembly.requested = 0;
                assembly.order = next_order_++;
                assembly.extended = packet.extended;
                assembly.open = true;
                assembly.done = false;
                assembly.tail_noticed = false;
                assembly.cut = false;
                assembly.failed = false;
                assembly.resend_closed = false;
                return &assembly;
            }

            // Sizes the packet tracking of every slot for the largest buffer, so that receiving does not allocate.
            void reserve_tracking()
            {
                std::size_t stride = packet_size_ - MAX_HEADERS;
                if (stride_ != 0)
                {
                    stride = std::min(stride, stride_);
                }
                std::size_t const packets = largest_buffer_ / stride + 3;
                for (auto& assembly : assemblies_)
                {
                    assembly.received.reserve(packets);
                    assembly.since.reserve(packets);
                }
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

            // Payload packet n carries the bytes from (n - 1) strides. The stride is the size of payload packet 1;
            // until it arrives, the stride of the last complete frame, or the one the packet size gives.
            void place(Assembly& assembly, uint32_t packet_id, std::span<uint8_t const> data)
            {
                std::size_t const size = data.size();
                if (packet_id == 0 or size == 0)
                {
                    assembly.failed = true;
                    return;
                }
                if (packet_id == 1 and size != assembly.stride)
                {
                    if (assembly.last_payload != 0)
                    {
                        mismatch(assembly);
                        return;
                    }
                    assembly.stride = size;
                }
                // Only the last payload packet may be shorter than the stride.
                bool const shorter = size < assembly.stride;
                bool const after_short = assembly.short_payload != 0 and packet_id > assembly.short_payload;
                bool const not_last = assembly.short_payload != 0 or packet_id < assembly.last_payload
                                      or (assembly.trailer and packet_id + 1 != *assembly.trailer);
                if (size > assembly.stride or after_short or (shorter and not_last))
                {
                    mismatch(assembly);
                    return;
                }
                if (shorter)
                {
                    assembly.short_payload = packet_id;
                }
                assembly.last_payload = std::max(assembly.last_payload, packet_id);

                std::span<uint8_t> const buffer = assembly.frame.buffer;
                std::size_t const offset = (packet_id - std::size_t{1}) * assembly.stride;
                if (offset >= buffer.size())
                {
                    assembly.cut = true;
                    return;
                }
                std::size_t const length = std::min(size, buffer.size() - offset);
                std::memcpy(buffer.data() + offset, data.data(), length);
                if (length < size)
                {
                    assembly.cut = true;
                }
                assembly.frame.size = std::max(assembly.frame.size, offset + length);
            }

            void mismatch(Assembly& assembly)
            {
                assembly.failed = true;
                ++statistics_.stride_mismatches;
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

            // The device moved on: what did not arrive after the last packet received, trailer included, is missing.
            void notice_tail(Assembly& assembly, steady_clock::time_point now)
            {
                assembly.tail_noticed = true;
                auto const end = static_cast<uint32_t>(assembly.received.size());
                if (assembly.trailer or not resend_ or assembly.next_expected >= end)
                {
                    return;
                }
                for (uint32_t id = assembly.next_expected; id < end; ++id)
                {
                    if (assembly.received[id] == UNSEEN)
                    {
                        assembly.received[id] = MISSING;
                        assembly.since[id] = now;
                    }
                }
                next_resend_scan_ = std::min(next_resend_scan_, now + resend_delay_);
                assembly.next_expected = end;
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
                    if (not assembly.open or assembly.done or assembly.resend_closed)
                    {
                        continue;
                    }
                    auto const size = static_cast<uint32_t>(assembly.received.size());
                    uint32_t end = std::min(assembly.next_expected, size);
                    if (assembly.trailer)
                    {
                        end = std::min(end, *assembly.trailer + 1);
                    }
                    std::optional<uint32_t> run;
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
                            request(assembly, *run, id - 1, id == size and not assembly.trailer, now);
                            run.reset();
                        }
                    }
                }
            }

            void request(Assembly& assembly, uint32_t first, uint32_t last, bool to_trailer, steady_clock::time_point now)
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
                if (to_trailer)
                {
                    last = UP_TO_TRAILER;
                }

                // Payload: channel index, 16-bit block id (0 with extended ids), first and last packet ids,
                // then the 64-bit block id with extended ids.
                std::array<uint8_t, 20> payload{};
                std::size_t size = 12;
                uint8_t flags = 0;
                if (assembly.extended)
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

            Assembly* oldest()
            {
                Assembly* first = nullptr;
                for (auto& assembly : assemblies_)
                {
                    if (assembly.open and (first == nullptr or assembly.order < first->order))
                    {
                        first = &assembly;
                    }
                }
                return first;
            }

            // Frames come back in the order they started: a finished frame waits for the older ones. Those that a
            // resend can no longer recover finish with what they received.
            void finish(Assembly& assembly)
            {
                settle(assembly);
                for (auto& older : assemblies_)
                {
                    if (older.open and not older.done and older.order < assembly.order and (not resend_ or older.resend_closed))
                    {
                        settle(older);
                    }
                }
                release();
            }

            void settle(Assembly& assembly)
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
                assembly.done = true;

                // Payload packet 1 of a complete frame with more than one gives the device's stride.
                if (frame.status == FrameStatus::complete and *assembly.trailer > 2 and assembly.stride != stride_)
                {
                    stride_ = assembly.stride;
                    statistics_.observed_stride = static_cast<uint32_t>(stride_);
                    reserve_tracking();
                }
            }

            void release()
            {
                for (Assembly* first = oldest(); first != nullptr and first->done; first = oldest())
                {
                    ready_.push_back(first->frame);
                    last_finished_ = first->frame.block_id;
                    first->open = false;
                }
            }

            // Some devices send the leader before a long exposure: the newest frame holding only its leader waits.
            bool awaits_data(Assembly const& assembly) const
            {
                if (assembly.next_expected != 1)
                {
                    return false;
                }
                for (auto const& other : assemblies_)
                {
                    if (other.open and other.order > assembly.order)
                    {
                        return false;
                    }
                }
                return true;
            }

            void service(steady_clock::time_point now)
            {
                for (auto& assembly : assemblies_)
                {
                    if (not assembly.open or assembly.done or awaits_data(assembly))
                    {
                        continue;
                    }
                    if (now - assembly.last_packet >= frame_timeout_)
                    {
                        finish(assembly);
                    }
                    else if (not assembly.tail_noticed and now - assembly.last_packet >= resend_timeout_)
                    {
                        notice_tail(assembly, now);
                    }
                }
                if (now >= next_resend_scan_)
                {
                    request_resends(now);
                }
            }

            steady_clock::time_point next_wake(steady_clock::time_point deadline) const
            {
                steady_clock::time_point next = std::min(deadline, next_resend_scan_);
                for (auto const& assembly : assemblies_)
                {
                    if (not assembly.open or assembly.done or awaits_data(assembly))
                    {
                        continue;
                    }
                    next = std::min(next, later(assembly.last_packet, frame_timeout_));
                    if (resend_ and not assembly.tail_noticed)
                    {
                        next = std::min(next, later(assembly.last_packet, resend_timeout_));
                    }
                }
                return next;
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

            result<uint32_t> read32(uint32_t address)
            {
                std::array<uint8_t, 4> bytes{};
                auto done = device_.read(address, bytes);
                if (not done)
                {
                    return std::unexpected(done.error());
                }
                return load<std::endian::big, uint32_t>(bytes.data());
            }

            result<void> write32(uint32_t address, uint32_t value)
            {
                std::array<uint8_t, 4> bytes{};
                store<std::endian::big, uint32_t>(bytes.data(), value);
                return device_.write(address, bytes);
            }

            // A packet from the host to the device's stream source port lets the device's packets through a
            // stateful firewall (GigE Vision 11.11). Devices without SCSP need none.
            result<void> open_firewall()
            {
                auto capability = read32(bootstrap::STREAMING_CAPABILITY);
                if (not capability)
                {
                    return std::unexpected(capability.error());
                }
                if ((*capability & bootstrap::STREAMING_SCSP) == 0)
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
            result<uint16_t> test_packet(uint16_t size)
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
                if (actual <= MAX_HEADERS)
                {
                    return make_unexpected(Errc::protocol_error);
                }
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
            std::size_t largest_buffer_{0};
            std::array<Assembly, MAX_OPEN_FRAMES> assemblies_;
            std::vector<Frame> ready_; // finished, oldest first
            std::optional<uint64_t> last_finished_;
            std::optional<uint64_t> refused_; // the last block that found no buffer
            uint64_t next_order_{0};
            uint64_t tick_frequency_{0};
            std::size_t stride_{0}; // of the last complete frame, 0 until one
            StreamStatistics statistics_{};
            steady_clock::time_point next_resend_scan_{steady_clock::time_point::max()};
            uint16_t resend_id_{0};
            uint16_t packet_size_{0};
            bool open_{false};
        };
    }

    result<std::unique_ptr<Stream>> Stream::open(Device& device, StreamOptions options)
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
