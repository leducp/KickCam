#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <optional>
#include <tuple>
#include <vector>

#include "System.h"
#include "kickcam/Error.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/bytes.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Stream.h"
#include "gev/Bootstrap.h"
#include "gev/Gvcp.h"
#include "gev/Gvsp.h"
#include "gev/Jpeg.h"
#include "gev/Register32.h"
#include "gev/Socket.h"

namespace kickcam::gev
{
    namespace
    {
        constexpr std::size_t MAX_HEADERS = gvsp::IP_UDP_HEADERS + gvsp::EXTENDED_HEADER_SIZE;
        constexpr milliseconds TEST_PACKET_WAIT{30};

        constexpr std::size_t MAX_OPEN_FRAMES = 4;

        constexpr int64_t LATE_WINDOW = 100;

        constexpr int PACKETS_PAST_DEADLINE = 1024;

        enum PacketState : uint8_t
        {
            UNSEEN,
            RECEIVED,
            MISSING,   // a later packet arrived first
            REQUESTED, // asked for with PACKETRESEND
        };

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
            uint64_t bound{0};             // payload bytes the leader announces at most, 0 before it
            uint16_t payload_type{0};
            uint16_t trailer_type{0};
            uint32_t trailer_height{0};
            uint64_t order{0};
            steady_clock::time_point last_packet;
            bool extended{false};
            bool open{false};
            bool done{false};              // finished, returned once the older frames are
            bool tail_noticed{false};
            bool cut{false};
            bool failed{false};
            bool resend_closed{false};     // the budget is spent, or the device said the data is gone
            bool leader_requested{false};
        };

        class StreamChannel final : public Stream
        {
        public:
            StreamChannel(Device& device, Socket socket, int receive_buffer, StreamOptions const& options)
                : device_{device}
                , socket_{std::move(socket)}
                , descriptor_{socket_.descriptor(), POLLIN, 0}
                , options_{options}
                , receive_buffer_{receive_buffer}
                , datagram_(UINT16_MAX)
            {
                free_buffers_.reserve(64);
                ready_.reserve(2 * MAX_OPEN_FRAMES);
            }

            // Destruction cannot be stepped: it restores the packet size of a negotiation under way, then closes.
            ~StreamChannel() override
            {
                if (not open_)
                {
                    return;
                }
                if (auto closed = close(); not closed and closed.error() == Errc::again)
                {
                    std::ignore = close();
                }
            }

            result<void> configure(StreamOptions const& options)
            {
                // Port 0 first: the channel takes no new destination while open [R-561ca].
                auto done = write32(device_, bootstrap::SCP, 0);
                if (done and options.packet_size != 0)
                {
                    done = write32(device_, bootstrap::SCPS, bootstrap::SCPS_DO_NOT_FRAGMENT | options.packet_size);
                }
                if (done)
                {
                    done = write32(device_, bootstrap::SCDA, load<std::endian::big, uint32_t>(device_.local_address().bytes.data()));
                }
                if (done)
                {
                    done = write32(device_, bootstrap::SCP, socket_.port());
                }
                if (not done)
                {
                    return done;
                }
                open_ = true;
                auto size = read32(device_, bootstrap::SCPS);
                if (not size)
                {
                    return std::unexpected(size.error());
                }
                if ((*size & bootstrap::SCPS_SIZE) <= MAX_HEADERS)
                {
                    return make_unexpected(Errc::protocol_error);
                }
                packet_size_ = static_cast<uint16_t>(*size & bootstrap::SCPS_SIZE);

                // Optional [CR-461cd]: without it, the device has no timestamp counter.
                auto high = read_optional32(device_, bootstrap::TIMESTAMP_TICK_FREQUENCY_HIGH);
                if (not high)
                {
                    return std::unexpected(high.error());
                }
                auto low = read_optional32(device_, bootstrap::TIMESTAMP_TICK_FREQUENCY_LOW);
                if (not low)
                {
                    return std::unexpected(low.error());
                }
                tick_frequency_ = (uint64_t{*high} << 32) | *low;

                auto capability = read32(device_, bootstrap::GVCP_CAPABILITY);
                if (not capability)
                {
                    return std::unexpected(capability.error());
                }
                if ((*capability & bootstrap::CAPABILITY_PACKETRESEND) == 0)
                {
                    options_.resend = false;
                }
                return open_firewall();
            }

            result<uint16_t> negotiate_packet_size(uint16_t max) override
            {
                if (not negotiation_)
                {
                    auto previous = read32(device_, bootstrap::SCPS);
                    if (not previous)
                    {
                        return std::unexpected(previous.error());
                    }
                    negotiation_ = Negotiation{*previous, gvsp::MIN_PACKET_SIZE, max};
                    return make_unexpected(Errc::again);
                }
                Negotiation& probe = *negotiation_;
                result<void> done{};
                switch (probe.phase)
                {
                    case Probe::size:
                    {
                        if (probe.low > probe.high)
                        {
                            return keep();
                        }
                        probe.size = (probe.low + probe.high) / 2 / 4 * 4;
                        done = write32(device_, bootstrap::SCPS, bootstrap::SCPS_DO_NOT_FRAGMENT | probe.size);
                        probe.phase = Probe::rounded;
                        break;
                    }
                    case Probe::rounded:
                    {
                        // The device rounds the size to what it supports.
                        auto rounded = read32(device_, bootstrap::SCPS);
                        if (rounded and (*rounded & bootstrap::SCPS_SIZE) <= MAX_HEADERS)
                        {
                            rounded = make_unexpected(Errc::protocol_error);
                        }
                        done = rounded.transform([&](uint32_t value) { probe.actual = static_cast<uint16_t>(value & bootstrap::SCPS_SIZE); });
                        probe.phase = Probe::fire;
                        break;
                    }
                    case Probe::fire:
                    {
                        done = write32(device_, bootstrap::SCPS, bootstrap::SCPS_FIRE_TEST_PACKET | bootstrap::SCPS_DO_NOT_FRAGMENT | probe.actual);
                        probe.deadline = steady_clock::now() + TEST_PACKET_WAIT;
                        probe.phase = Probe::wait;
                        break;
                    }
                    case Probe::restore:
                    {
                        return restore(probe.failure);
                    }
                    case Probe::wait:
                    {
                        auto reached = test_packet(probe.actual);
                        if (not reached)
                        {
                            done = std::unexpected(reached.error());
                            break;
                        }
                        if (not *reached and steady_clock::now() < probe.deadline)
                        {
                            return make_unexpected(Errc::again);
                        }
                        if (*reached)
                        {
                            probe.best = probe.actual;
                            probe.low = probe.size + 4;
                        }
                        else
                        {
                            probe.high = probe.size - 4;
                        }
                        probe.phase = Probe::size;
                        break;
                    }
                }
                if (not done)
                {
                    probe.phase = Probe::restore;
                    probe.failure = done.error();
                }
                return make_unexpected(Errc::again);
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

            result<Frame> next_frame(nanoseconds timeout) override
            {
                if (not open_)
                {
                    return make_unexpected(Errc::timeout);
                }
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

            StreamStatus current_status() const override
            {
                return {.capture_mode = CaptureMode::copy,
                        .packet_size = packet_size_,
                        .receive_buffer = receive_buffer_,
                        .frames_dropped = frames_dropped_};
            }

            result<void> close() override
            {
                if (not device_.has_control())
                {
                    open_ = false;
                    return {};
                }
                if (negotiation_)
                {
                    return restore(make_error_code(Errc::again)).transform([](uint16_t) {});
                }
                open_ = false;
                return write32(device_, bootstrap::SCP, 0);
            }

        private:
            Readiness current_readiness() const override
            {
                if (not open_)
                {
                    return {};
                }
                if (negotiation_)
                {
                    steady_clock::time_point due = steady_clock::time_point::min();
                    if (negotiation_->phase == Probe::wait)
                    {
                        due = negotiation_->deadline;
                    }
                    return {std::span{&descriptor_, 1}, due};
                }
                if (not ready_.empty())
                {
                    return {std::span{&descriptor_, 1}, steady_clock::time_point::min()};
                }
                return {std::span{&descriptor_, 1}, next_wake(steady_clock::time_point::max())};
            }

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
                    if (error or ignored(packet->block_id, now))
                    {
                        return;
                    }
                    if (late(*packet))
                    {
                        // A fresh leader can restart block numbering at AcquisitionStart.
                        if (packet->format != gvsp::Format::leader or packet->resent)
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
                    assembly = start(*packet, now);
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
                std::size_t const packets = tracked(*assembly);
                if (id >= assembly->received.size() and id < packets)
                {
                    // Packet 1 can reveal a smaller stride than the tracking arrays allow.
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
                        auto trailer = gvsp::decode_trailer(packet->data);
                        if (not trailer)
                        {
                            assembly->failed = true;
                            break;
                        }
                        assembly->trailer_type = trailer->payload_type;
                        assembly->trailer_height = trailer->height;
                        assembly->trailer = id;
                        if (assembly->short_payload != 0 and assembly->short_payload + 1 != id)
                        {
                            assembly->failed = true;
                        }
                        break;
                    }
                    default:
                    {
                        assembly->failed = true;
                        break;
                    }
                }
                if (assembly->failed or (assembly->trailer and complete(*assembly)))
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

            // Legacy block IDs wrap from 65535 to 1 (GigE Vision 2.2, figure 24-3). Compare their signed 16-bit
            // difference.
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
                ignored_.fill({});
            }

            // An entry expires a frame timeout after its last packet: a legacy block id comes back after its wrap.
            bool ignored(uint64_t block_id, steady_clock::time_point now)
            {
                for (auto& entry : ignored_)
                {
                    if (entry.block_id == block_id and now - entry.last < options_.frame_timeout)
                    {
                        entry.last = now;
                        return true;
                    }
                }
                return false;
            }

            void ignore(uint64_t block_id, steady_clock::time_point now)
            {
                ignored_[next_ignored_] = {block_id, now};
                next_ignored_ = (next_ignored_ + 1) % ignored_.size();
            }

            // Drop the entire block if it starts without a buffer, even if one is queued later.
            Assembly* start(gvsp::Packet const& packet, steady_clock::time_point now)
            {
                if (free_buffers_.empty())
                {
                    ignore(packet.block_id, now);
                    ++frames_dropped_;
                    return nullptr;
                }
                auto slot = std::ranges::find(assemblies_, false, &Assembly::open);
                if (slot == assemblies_.end())
                {
                    finish(*oldest());
                    slot = std::ranges::find(assemblies_, false, &Assembly::open);
                }
                Assembly& assembly = *slot;
                // Keep the tracking capacity: no allocation on the frame path.
                std::vector<uint8_t> received = std::move(assembly.received);
                std::vector<steady_clock::time_point> since = std::move(assembly.since);
                assembly = Assembly{};
                assembly.received = std::move(received);
                assembly.since = std::move(since);
                assembly.frame.buffer = free_buffers_.back();
                assembly.frame.block_id = packet.block_id;
                free_buffers_.pop_back();
                assembly.stride = gvsp::data_per_packet(packet_size_, packet.extended);
                if (stride_ != 0)
                {
                    assembly.stride = stride_;
                }
                assembly.received.assign(tracked(assembly), UNSEEN);
                assembly.since.resize(assembly.received.size());
                assembly.order = next_order_++;
                assembly.extended = packet.extended;
                assembly.open = true;
                return &assembly;
            }

            // Reserve tracking for the largest buffer and strides down to half the SCPS estimate. Smaller strides can
            // exceed the reserved packet IDs.
            void reserve_tracking()
            {
                std::size_t const stride = std::max<std::size_t>(gvsp::data_per_packet(packet_size_, true) / 2, 1);
                std::size_t const packets = largest_buffer_ / stride + 3;
                for (auto& assembly : assemblies_)
                {
                    assembly.received.reserve(packets);
                    assembly.since.reserve(packets);
                }
            }

            static std::size_t tracked(Assembly const& assembly)
            {
                return std::min(assembly.frame.buffer.size() / assembly.stride + 3, assembly.received.capacity());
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
                assembly.payload_type = leader->payload_type;
                if (gvsp::base_type(leader->payload_type) == gvsp::JPEG)
                {
                    if (not assembly.extended)
                    {
                        assembly.failed = true;
                        return;
                    }
                    assembly.bound = leader->payload_data_size;
                    frame.pixel_format = pfnc::JPEG;
                    frame.device_timestamp = to_nanoseconds(leader->timestamp, leader->tick_frequency);
                    return;
                }
                if (gvsp::base_type(leader->payload_type) != gvsp::IMAGE)
                {
                    assembly.failed = true;
                    return;
                }
                frame.pixel_format = leader->pixel_format;
                frame.width = leader->width;
                frame.height = leader->height;
                frame.offset_x = leader->offset_x;
                frame.offset_y = leader->offset_y;
                frame.padding_x = leader->padding_x;
                frame.padding_y = leader->padding_y;
                frame.device_timestamp = to_nanoseconds(leader->timestamp, tick_frequency_);
                uint64_t const bits = (leader->pixel_format >> 16) & 0xFF; // PFNC: bits per pixel
                assembly.bound = (leader->width * bits / 8 + leader->padding_x) * leader->height + leader->padding_y;
            }

            // Until packet 1 sets the stride, use the last complete frame's stride or the SCPS estimate.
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
                        assembly.failed = true;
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
                    assembly.failed = true;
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

            bool complete(Assembly const& assembly) const
            {
                std::size_t const last = std::min<std::size_t>(*assembly.trailer, assembly.received.size() - 1);
                return std::all_of(assembly.received.begin(), assembly.received.begin() + static_cast<std::ptrdiff_t>(last) + 1,
                                   [](uint8_t state) { return state == RECEIVED; });
            }

            void notice_missing(Assembly& assembly, uint32_t packet_id, steady_clock::time_point now)
            {
                if (packet_id < assembly.next_expected)
                {
                    return;
                }
                mark_missing(assembly, packet_id, now);
                assembly.next_expected = packet_id + 1;
            }

            void notice_tail(Assembly& assembly, steady_clock::time_point now)
            {
                assembly.tail_noticed = true;
                auto const end = static_cast<uint32_t>(assembly.received.size());
                if (assembly.trailer or not options_.resend or assembly.next_expected >= end)
                {
                    return;
                }
                mark_missing(assembly, end, now);
                assembly.next_expected = end;
            }

            // Marks the unseen packets in [next_expected, end).
            void mark_missing(Assembly& assembly, uint32_t end, steady_clock::time_point now)
            {
                for (uint32_t id = assembly.next_expected; id < end; ++id)
                {
                    if (assembly.received[id] == UNSEEN)
                    {
                        assembly.received[id] = MISSING;
                        assembly.since[id] = now;
                    }
                }
                if (end > assembly.next_expected)
                {
                    next_resend_scan_ = std::min(next_resend_scan_, now + options_.resend_delay);
                }
            }

            void request_resends(steady_clock::time_point now)
            {
                next_resend_scan_ = steady_clock::time_point::max();
                if (not options_.resend)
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
                            nanoseconds wait = options_.resend_delay;
                            if (assembly.received[id] == REQUESTED)
                            {
                                wait = options_.resend_timeout;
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
                // Charge an open tail against the leader's payload bound.
                std::size_t count = last - first + 1;
                if (to_trailer and assembly.bound != 0)
                {
                    count = std::max(gvsp::trailer_id(assembly.bound, assembly.stride), first) - first + 1;
                }
                auto const budget = static_cast<std::size_t>(options_.resend_budget * static_cast<double>(assembly.received.size()));
                if (assembly.requested + count > budget)
                {
                    assembly.resend_closed = true;
                    return;
                }
                assembly.requested += count;
                if (first == 0)
                {
                    assembly.leader_requested = true;
                }
                for (uint32_t id = first; id <= last; ++id)
                {
                    assembly.received[id] = REQUESTED;
                    assembly.since[id] = now;
                }
                next_resend_scan_ = std::min(next_resend_scan_, now + options_.resend_timeout);
                if (to_trailer)
                {
                    last = gvcp::LEGACY_UP_TO_TRAILER;
                    if (assembly.extended)
                    {
                        last = gvcp::UP_TO_TRAILER;
                    }
                }
                resend_id_ = gvcp::next_id(resend_id_);
                gvcp::Packet packet;
                gvcp::Resend const resend{assembly.frame.block_id, first, last, assembly.extended};
                std::ignore = socket_.send(device_.endpoint(), gvcp::encode_resend(packet, resend_id_, resend));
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

            void finish(Assembly& assembly)
            {
                settle(assembly);
                for (auto& older : assemblies_)
                {
                    if (older.open and not older.done and older.order < assembly.order and (not options_.resend or older.resend_closed))
                    {
                        settle(older);
                    }
                }
                release();
            }

            void settle(Assembly& assembly)
            {
                Frame& frame = assembly.frame;
                bool const received = assembly.trailer and complete(assembly);
                frame.status = FrameStatus::missing_packets;
                if (received)
                {
                    frame.status = FrameStatus::complete;
                }
                if (assembly.cut)
                {
                    frame.status = FrameStatus::too_large;
                }
                if (received and assembly.trailer_type != assembly.payload_type)
                {
                    assembly.failed = true;
                }
                if (received and gvsp::base_type(assembly.payload_type) == gvsp::IMAGE)
                {
                    if (assembly.trailer_height > frame.height)
                    {
                        assembly.failed = true;
                    }
                    else
                    {
                        frame.height = assembly.trailer_height;
                    }
                }
                if (received and gvsp::base_type(assembly.payload_type) == gvsp::JPEG and not assembly.failed)
                {
                    end_jpeg(assembly);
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
                }
            }

            // A full last packet can contain padding past EOI and the buffer end.
            void end_jpeg(Assembly& assembly)
            {
                Frame& frame = assembly.frame;
                auto image = jpeg::parse(frame.buffer.first(frame.size), jpeg::Scan::to_eoi);
                if (not image)
                {
                    assembly.failed = not assembly.cut;
                    return;
                }
                frame.status = FrameStatus::complete;
                frame.width = image->width;
                frame.height = image->height;
                frame.size = image->size;
            }

            void release()
            {
                for (Assembly* first = oldest(); first != nullptr and first->done; first = oldest())
                {
                    ready_.push_back(first->frame);
                    last_finished_ = first->frame.block_id;
                    first->open = false;
                    // Without extended status codes, a legacy device resends with status SUCCESS [CO-202st]: a late
                    // copy of a leader asked for twice would read as a fresh leader restarting the numbering.
                    if (first->leader_requested)
                    {
                        ignore(first->frame.block_id, steady_clock::now());
                    }
                }
            }

            // A leader may arrive before exposure. Keep the newest leader-only frame open.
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
                    if (now - assembly.last_packet >= options_.frame_timeout)
                    {
                        finish(assembly);
                    }
                    else if (not assembly.tail_noticed and now - assembly.last_packet >= options_.resend_timeout)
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
                    next = std::min(next, later(assembly.last_packet, options_.frame_timeout));
                    if (options_.resend and not assembly.tail_noticed)
                    {
                        next = std::min(next, later(assembly.last_packet, options_.resend_timeout));
                    }
                }
                return next;
            }

            // A time past the nanoseconds range reads as no timestamp.
            static nanoseconds to_nanoseconds(uint64_t ticks, uint64_t frequency)
            {
                if (frequency == 0)
                {
                    return nanoseconds{0};
                }
                unsigned __int128 const time = static_cast<unsigned __int128>(ticks) * 1'000'000'000 / frequency;
                if (time > static_cast<unsigned __int128>(INT64_MAX))
                {
                    return nanoseconds{0};
                }
                return nanoseconds{static_cast<int64_t>(time)};
            }

            // A packet to SCSP opens a stateful firewall for incoming stream packets (GigE Vision 11.11). Skip devices
            // without SCSP, or without the capability register, mandatory only since GigE Vision 2.0 [R-456cd].
            result<void> open_firewall()
            {
                auto capability = read_optional32(device_, bootstrap::STREAMING_CAPABILITY);
                if (not capability)
                {
                    return std::unexpected(capability.error());
                }
                if ((*capability & bootstrap::STREAMING_SCSP) == 0)
                {
                    return {};
                }
                auto source = read32(device_, bootstrap::SCSP);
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

            // A late test packet can belong to a previous size.
            result<bool> test_packet(uint16_t size)
            {
                while (true)
                {
                    auto received = socket_.receive(datagram_, steady_clock::time_point::min());
                    if (not received)
                    {
                        if (received.error() == Errc::timeout)
                        {
                            return false;
                        }
                        return std::unexpected(received.error());
                    }
                    if (received->size + gvsp::IP_UDP_HEADERS == size)
                    {
                        return true;
                    }
                }
            }

            result<uint16_t> keep()
            {
                Negotiation const probe = *negotiation_;
                if (probe.best == 0)
                {
                    return restore(make_error_code(Errc::timeout));
                }
                negotiation_.reset();
                auto kept = write32(device_, bootstrap::SCPS, bootstrap::SCPS_DO_NOT_FRAGMENT | probe.best);
                if (not kept)
                {
                    negotiation_ = probe;
                    negotiation_->phase = Probe::restore;
                    negotiation_->failure = kept.error();
                    return make_unexpected(Errc::again);
                }
                packet_size_ = probe.best;
                stride_ = 0;
                reserve_tracking();
                return probe.best;
            }

            // The device holds the last size tried.
            result<uint16_t> restore(Error failure)
            {
                uint32_t const previous = negotiation_->previous;
                negotiation_.reset();
                auto restored = write32(device_, bootstrap::SCPS, previous & ~bootstrap::SCPS_FIRE_TEST_PACKET);
                if (not restored)
                {
                    return std::unexpected(restored.error());
                }
                return std::unexpected(std::move(failure));
            }

            enum class Probe
            {
                size,
                rounded,
                fire,
                wait,
                restore,
            };

            struct Negotiation
            {
                uint32_t previous;
                uint32_t low;
                uint32_t high;
                Probe phase{Probe::size};
                uint32_t size{0};
                uint16_t actual{0};
                uint16_t best{0};
                steady_clock::time_point deadline{};
                Error failure{};
            };

            Device& device_;
            Socket socket_;
            pollfd descriptor_;
            StreamOptions options_;
            int receive_buffer_;
            std::vector<uint8_t> datagram_;
            std::vector<std::span<uint8_t>> free_buffers_;
            std::size_t largest_buffer_{0};
            std::array<Assembly, MAX_OPEN_FRAMES> assemblies_;
            std::vector<Frame> ready_; // finished, oldest first
            std::optional<uint64_t> last_finished_;
            struct Ignored
            {
                uint64_t block_id{0}; // 0 for none
                steady_clock::time_point last{};
            };
            std::array<Ignored, MAX_OPEN_FRAMES> ignored_{}; // blocks that found no buffer, or released after a leader resend
            std::size_t next_ignored_{0};
            uint64_t next_order_{0};
            uint64_t tick_frequency_{0};
            std::size_t stride_{0}; // of the last complete frame, 0 until one
            uint64_t frames_dropped_{0};
            steady_clock::time_point next_resend_scan_{steady_clock::time_point::max()};
            uint16_t resend_id_{0};
            uint16_t packet_size_{0};
            bool open_{false};
            std::optional<Negotiation> negotiation_; // while negotiate_packet_size() returns Errc::again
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
        auto stream = std::make_unique<StreamChannel>(device, std::move(*socket), *sized, options);
        auto configured = stream->configure(options);
        if (not configured)
        {
            return std::unexpected(configured.error());
        }
        return stream;
    }
}
