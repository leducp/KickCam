#include <algorithm>
#include <array>
#include <cassert>
#include <cerrno>
#include <cstring>
#include <tuple>
#include <utility>
#include <vector>

#include "System.h"
#include "u3v/Block.h"
#include "u3v/Bootstrap.h"
#include "u3v/Plan.h"
#include "u3v/UsbDevice.h"

namespace kickcam::u3v
{
    namespace
    {
        constexpr std::size_t BUFFERS = 32;
        constexpr std::size_t BLOCKS = 16;
        constexpr milliseconds DRAIN_TIMEOUT{1000};
        constexpr milliseconds SUBMIT_RETRY{10};

        enum class State : uint8_t
        {
            idle,     // the caller's
            pending,  // queued by the caller, not yet given to a block
            in_block,
            rejected, // too small: comes back unused from the next wait
            aborted,  // its block was lost to a recovery: comes back from the next wait
        };

        struct Slot
        {
            std::span<uint8_t> buffer;
            State state{State::idle};
            uint64_t order{0}; // when the caller queued it
        };

        struct Block
        {
            Slot* slot{nullptr};
            std::size_t submitted{0}; // transfers
            std::size_t outstanding{0};
            std::size_t leader{0};    // bytes received
            std::size_t trailer{0};
            std::size_t valid{0};     // payload bytes up to and including the first short transfer
            bool cut{false};          // a payload transfer came short: the later ones carry nothing valid
        };

        struct Transfer
        {
            std::size_t block{0};
            std::size_t index{0}; // in its block
            std::size_t length{0};
            bool busy{false};
        };

        enum class Part : uint8_t
        {
            leader,
            payload,
            final2,
            trailer,
        };

        struct Piece
        {
            Part part;
            std::size_t offset; // in the payload
            std::size_t length;
        };

        class UsbStream final : public Stream
        {
        public:
            UsbStream(UsbDevice& device, Plan const& plan)
                : device_{device}
                , usb_{device.usb()}
                , channel_{*device.channel()}
                , plan_{plan}
                , pieces_{transfers(plan)}
                , tail_{std::size_t{plan.count} * plan.transfer + plan.final1}
                , leaders_(BLOCKS * plan.leader)
                , trailers_(BLOCKS * plan.trailer)
                , scratch_(BLOCKS * plan.final2)
            {
                device_.attach(true);
            }

            ~UsbStream() override
            {
                std::ignore = close();
                if (not closed_)
                {
                    // usbfs can still write at reap. Keep the buffers until device close cancels the transfers.
                    device_.keep(std::move(leaders_));
                    device_.keep(std::move(trailers_));
                    device_.keep(std::move(scratch_));
                    device_.attach(false);
                }
            }

            void queue(std::span<uint8_t> buffer) override
            {
                assert(not buffer.empty());
                auto const idle = std::ranges::find(slots_, State::idle, &Slot::state);
                assert(idle != slots_.end());
                idle->buffer = buffer;
                idle->order = next_order_++;
                idle->state = State::pending;
            }

            result<Frame> next_frame(nanoseconds timeout) override
            {
                steady_clock::time_point const deadline = later(steady_clock::now(), timeout);
                while (true)
                {
                    Slot* returned = oldest(State::rejected);
                    FrameStatus status = FrameStatus::too_large;
                    if (returned == nullptr)
                    {
                        returned = oldest(State::aborted);
                        status = FrameStatus::aborted;
                    }
                    if (returned != nullptr)
                    {
                        return unused(*returned, status);
                    }
                    if (failed_)
                    {
                        return std::unexpected(failed_);
                    }
                    if (lost_)
                    {
                        return make_unexpected(Errc::device_lost);
                    }
                    // usb_ may now hold a replacement stream's transfers.
                    if (closed_)
                    {
                        return make_unexpected(Errc::timeout);
                    }

                    auto filled = fill();
                    if (not filled)
                    {
                        return fail(filled.error());
                    }
                    if (has(State::rejected))
                    {
                        continue;
                    }
                    steady_clock::time_point until = deadline;
                    if (retry_ > steady_clock::now())
                    {
                        until = std::min(deadline, retry_);
                    }
                    auto completion = usb_.reap(until);
                    if (not completion)
                    {
                        if (completion.error() != Errc::timeout)
                        {
                            return fail(completion.error());
                        }
                        if (steady_clock::now() < deadline)
                        {
                            continue;
                        }
                        return make_unexpected(Errc::timeout);
                    }
                    Frame frame{};
                    auto ready = completed(*completion, frame);
                    if (not ready)
                    {
                        return fail(ready.error());
                    }
                    if (*ready)
                    {
                        return frame;
                    }
                }
            }

            result<void> close() override
            {
                if (closed_)
                {
                    return {};
                }
                result<void> done{};
                if (not lost_)
                {
                    done = device_.put(channel_.sirm + bootstrap::SI_CONTROL, 0);
                }
                auto drained = drain();
                if (not drained)
                {
                    return drained;
                }
                for (Slot& slot : slots_)
                {
                    slot.state = State::idle;
                }
                // The device may still hold the rest of a block: the halt drops it.
                if (not lost_)
                {
                    auto reset = halt(usb_, channel_.endpoint.address);
                    if (reset)
                    {
                        reset = usb_.clear_halt(channel_.endpoint.address);
                    }
                    if (done)
                    {
                        done = reset;
                    }
                }
                closed_ = true;
                recovering_ = false;
                failed_ = {};
                device_.attach(false);
                return done;
            }

        private:
            Readiness current_readiness() const override
            {
                descriptor_ = usb_.descriptor();
                if (std::ranges::none_of(transfers_, &Transfer::busy))
                {
                    descriptor_.fd = -1;
                }
                if (failed_ or lost_ or has(State::rejected) or has(State::aborted))
                {
                    return {{}, steady_clock::time_point::min()};
                }
                steady_clock::time_point due = steady_clock::time_point::max();
                if (submittable())
                {
                    due = retry_;
                }
                return {std::span{&descriptor_, 1}, due};
            }

            std::unexpected<std::error_code> fail(std::error_code error)
            {
                if (error == Errc::device_lost)
                {
                    lost_ = true;
                }
                return std::unexpected(error);
            }

            bool has(State state) const
            {
                return std::ranges::find(slots_, state, &Slot::state) != slots_.end();
            }

            Slot* oldest(State state)
            {
                Slot* found = nullptr;
                for (Slot& slot : slots_)
                {
                    if (slot.state == state and (found == nullptr or slot.order < found->order))
                    {
                        found = &slot;
                    }
                }
                return found;
            }

            Frame unused(Slot& slot, FrameStatus status)
            {
                slot.state = State::idle;
                Frame frame{};
                frame.buffer = slot.buffer;
                frame.status = status;
                frame.host_timestamp = steady_clock::now();
                return frame;
            }

            Block const& newest() const
            {
                return blocks_[(first_ + count_ - 1) % BLOCKS];
            }

            bool opening() const
            {
                return count_ == 0 or newest().submitted == pieces_;
            }

            Piece piece_of(std::size_t index) const
            {
                if (index == 0)
                {
                    return {Part::leader, 0, plan_.leader};
                }
                std::size_t rest = index - 1;
                if (rest < plan_.count)
                {
                    return {Part::payload, rest * plan_.transfer, plan_.transfer};
                }
                rest -= plan_.count;
                std::size_t const regular = std::size_t{plan_.count} * plan_.transfer;
                if (plan_.final1 != 0)
                {
                    if (rest == 0)
                    {
                        return {Part::payload, regular, plan_.final1};
                    }
                    --rest;
                }
                if (plan_.final2 != 0 and rest == 0)
                {
                    return {Part::final2, tail_, plan_.final2};
                }
                return {Part::trailer, 0, plan_.trailer};
            }

            // Final transfer 2 lands in the buffer when the whole transfer fits, else in the block's scratch.
            bool direct(std::span<uint8_t const> buffer) const
            {
                return buffer.size() - tail_ >= plan_.final2;
            }

            std::span<uint8_t> destination(std::size_t block, Piece const& piece)
            {
                std::span<uint8_t> const buffer = blocks_[block].slot->buffer;
                switch (piece.part)
                {
                    case Part::leader:  { return std::span{leaders_}.subspan(block * plan_.leader, plan_.leader); }
                    case Part::trailer: { return std::span{trailers_}.subspan(block * plan_.trailer, plan_.trailer); }
                    case Part::payload: { return buffer.subspan(piece.offset, piece.length); }
                    case Part::final2:
                    {
                        if (direct(buffer))
                        {
                            return buffer.subspan(piece.offset, piece.length);
                        }
                        return std::span{scratch_}.subspan(block * plan_.final2, plan_.final2);
                    }
                }
                return {};
            }

            bool submittable() const
            {
                if (closed_ or lost_ or failed_ or recovering_ or std::ranges::all_of(transfers_, &Transfer::busy))
                {
                    return false;
                }
                std::size_t index = 0;
                if (opening())
                {
                    if (count_ == BLOCKS or not has(State::pending))
                    {
                        return false;
                    }
                }
                else
                {
                    index = newest().submitted;
                }
                return in_flight_bytes_ + piece_of(index).length <= plan_.budget;
            }

            Slot* take_buffer()
            {
                while (true)
                {
                    Slot* slot = oldest(State::pending);
                    if (slot == nullptr)
                    {
                        return nullptr;
                    }
                    if (slot->buffer.size() >= plan_.payload)
                    {
                        slot->state = State::in_block;
                        return slot;
                    }
                    slot->state = State::rejected;
                }
            }

            // Start a block only with a queued buffer. The device waits for transfers.
            result<void> fill()
            {
                if (steady_clock::now() < retry_)
                {
                    return {};
                }
                while (submittable())
                {
                    if (opening())
                    {
                        Slot* slot = take_buffer();
                        if (slot == nullptr)
                        {
                            return {};
                        }
                        blocks_[(first_ + count_) % BLOCKS] = Block{slot};
                        ++count_;
                    }
                    std::size_t const block = (first_ + count_ - 1) % BLOCKS;
                    Piece const piece = piece_of(blocks_[block].submitted);
                    auto const free = std::ranges::find(transfers_, false, &Transfer::busy);
                    std::size_t const slot = static_cast<std::size_t>(free - transfers_.begin());
                    auto done = usb_.submit(slot, channel_.endpoint.address, destination(block, piece));
                    if (not done)
                    {
                        // Other processes share the Linux usbfs_memory_mb budget. Space can become available later.
                        if (done.error() == std::errc::not_enough_memory)
                        {
                            retry_ = steady_clock::now() + SUBMIT_RETRY;
                            return {};
                        }
                        return done;
                    }
                    *free = Transfer{block, blocks_[block].submitted, piece.length, true};
                    in_flight_bytes_ += piece.length;
                    ++blocks_[block].submitted;
                    ++blocks_[block].outstanding;
                }
                return {};
            }

            result<bool> completed(usb::Completion const& completion, Frame& frame)
            {
                Transfer& transfer = transfers_[completion.slot];
                assert(transfer.busy);
                transfer.busy = false;
                in_flight_bytes_ -= transfer.length;
                Block& block = blocks_[transfer.block];
                --block.outstanding;
                if (completion.error == ENODEV or completion.error == ESHUTDOWN)
                {
                    return make_unexpected(Errc::device_lost);
                }
                if (recovering_)
                {
                    return restart(frame);
                }
                if (completion.error != 0)
                {
                    return recover(completion.error == EPIPE, frame);
                }

                Piece const piece = piece_of(transfer.index);
                switch (piece.part)
                {
                    case Part::leader:  { block.leader = completion.length; break; }
                    case Part::trailer: { block.trailer = completion.length; break; }
                    case Part::payload:
                    case Part::final2:
                    {
                        if (not block.cut)
                        {
                            block.valid += completion.length;
                            block.cut = completion.length < piece.length;
                        }
                        break;
                    }
                }
                // Transfers of one endpoint finish in submission order: the oldest block finishes first.
                if (block.submitted != pieces_ or block.outstanding != 0)
                {
                    return false;
                }
                assert(transfer.block == first_);
                return finish(frame);
            }

            result<bool> finish(Frame& frame)
            {
                Block const& block = blocks_[first_];
                std::span<uint8_t> const buffer = block.slot->buffer;
                std::span<uint8_t const> const leader = std::span{leaders_}.subspan(first_ * plan_.leader, block.leader);
                std::span<uint8_t const> const trailer = std::span{trailers_}.subspan(first_ * plan_.trailer, block.trailer);
                auto checked = check_block(leader, trailer, std::min(block.valid, buffer.size()));
                if (not checked)
                {
                    return recover(false, frame);
                }
                if (plan_.final2 != 0 and not direct(buffer) and checked->size > tail_)
                {
                    std::memcpy(buffer.data() + tail_, scratch_.data() + first_ * plan_.final2, checked->size - tail_);
                }
                block.slot->state = State::idle;
                first_ = (first_ + 1) % BLOCKS;
                --count_;
                frame = *checked;
                frame.buffer = buffer;
                frame.host_timestamp = steady_clock::now();
                return true;
            }

            // Recovery aborts all in-flight blocks once their transfers are reaped. The device restarts from idle at
            // block 0. A stalled endpoint is already halted.
            result<bool> recover(bool stalled, Frame& frame)
            {
                recovering_ = true;
                stalled_ = stalled;
                for (std::size_t i = 0; i < transfers_.size(); ++i)
                {
                    if (transfers_[i].busy)
                    {
                        usb_.discard(i);
                    }
                }
                return restart(frame);
            }

            result<bool> restart(Frame& frame)
            {
                if (std::ranges::any_of(transfers_, &Transfer::busy))
                {
                    return false;
                }
                recovering_ = false;
                for (std::size_t i = 0; i < count_; ++i)
                {
                    blocks_[(first_ + i) % BLOCKS].slot->state = State::aborted;
                }
                count_ = 0;
                uint8_t const endpoint = channel_.endpoint.address;
                result<void> done{};
                if (not stalled_)
                {
                    done = halt(usb_, endpoint);
                }
                if (done)
                {
                    done = usb_.clear_halt(endpoint);
                }
                if (done)
                {
                    done = device_.put(channel_.sirm + bootstrap::SI_CONTROL, 1);
                }
                if (not done)
                {
                    failed_ = done.error();
                    if (failed_ == Errc::device_lost)
                    {
                        lost_ = true;
                    }
                }
                Slot* aborted = oldest(State::aborted);
                if (aborted == nullptr)
                {
                    return false;
                }
                frame = unused(*aborted, FrameStatus::aborted);
                return true;
            }

            // Unreaped transfers keep their buffers after cancellation fails. usbfs can still write at a later reap.
            result<void> drain()
            {
                for (std::size_t i = 0; i < transfers_.size(); ++i)
                {
                    if (transfers_[i].busy)
                    {
                        usb_.discard(i);
                    }
                }
                steady_clock::time_point const deadline = steady_clock::now() + DRAIN_TIMEOUT;
                while (std::ranges::any_of(transfers_, &Transfer::busy))
                {
                    auto completion = usb_.reap(deadline);
                    if (not completion)
                    {
                        return std::unexpected(completion.error());
                    }
                    Transfer& transfer = transfers_[completion->slot];
                    transfer.busy = false;
                    in_flight_bytes_ -= transfer.length;
                }
                count_ = 0;
                return {};
            }

            UsbDevice& device_;
            usb::Usb& usb_;
            Channel channel_;
            Plan plan_;
            std::size_t pieces_; // transfers per block
            std::size_t tail_;   // where final transfer 2 starts in the payload
            std::vector<uint8_t> leaders_;
            std::vector<uint8_t> trailers_;
            std::vector<uint8_t> scratch_;
            mutable pollfd descriptor_{};

            std::array<Slot, BUFFERS> slots_{};
            uint64_t next_order_{0};
            std::array<Block, BLOCKS> blocks_{};
            std::size_t first_{0};
            std::size_t count_{0};
            std::array<Transfer, usb::Usb::SLOTS> transfers_{};
            std::size_t in_flight_bytes_{0};
            steady_clock::time_point retry_{}; // no submission before, after the kernel ran out of transfer memory
            std::error_code failed_{};         // a failed recovery: every wait returns it until close
            bool recovering_{false};           // waiting for the cancelled transfers before the restart
            bool stalled_{false};
            bool lost_{false};
            bool closed_{false};
        };
    }

    result<std::unique_ptr<Stream>> open_stream(Device& device, StreamOptions options, std::size_t limit)
    {
        auto* opened = dynamic_cast<UsbDevice*>(&device);
        assert(opened != nullptr);
        assert(not opened->attached());
        if (not opened->channel() or opened->stranded())
        {
            return make_unexpected(Errc::not_available);
        }
        Channel const channel = *opened->channel();
        uint64_t info = 0;
        uint64_t payload = 0;
        uint64_t leader = 0;
        uint64_t trailer = 0;
        auto done = opened->fetch(channel.sirm + bootstrap::SI_INFO, 4, info);
        if (done)
        {
            done = opened->fetch(channel.sirm + bootstrap::SI_REQUIRED_PAYLOAD, 8, payload);
        }
        if (done)
        {
            done = opened->fetch(channel.sirm + bootstrap::SI_REQUIRED_LEADER, 4, leader);
        }
        if (done)
        {
            done = opened->fetch(channel.sirm + bootstrap::SI_REQUIRED_TRAILER, 4, trailer);
        }
        if (done and (info & bootstrap::SI_ADDITIONAL_MODES) != 0)
        {
            uint64_t modes = 0;
            done = opened->fetch(channel.sirm + bootstrap::SI_SUPPORTED_MODES, 4, modes);
            if (done and (modes & bootstrap::PAYLOAD_MODE_STANDARD) == 0)
            {
                return make_unexpected(Errc::not_implemented);
            }
            if (done)
            {
                done = opened->put(channel.sirm + bootstrap::SI_PAYLOAD_MODE, bootstrap::PAYLOAD_MODE_STANDARD);
            }
        }
        if (not done)
        {
            return std::unexpected(done.error());
        }

        Required const required{static_cast<uint32_t>(info), payload, static_cast<uint32_t>(leader),
                                static_cast<uint32_t>(trailer)};
        auto plan = make_plan(required, channel.endpoint.packet_size, options.transfer_size, options.in_flight, limit);
        if (not plan)
        {
            return std::unexpected(plan.error());
        }
        std::array<std::pair<uint64_t, uint32_t>, 6> const sizes{{
            {bootstrap::SI_MAXIMUM_LEADER, plan->leader},
            {bootstrap::SI_TRANSFER_SIZE, plan->transfer},
            {bootstrap::SI_TRANSFER_COUNT, plan->count},
            {bootstrap::SI_FINAL_TRANSFER1, plan->final1},
            {bootstrap::SI_FINAL_TRANSFER2, plan->final2},
            {bootstrap::SI_MAXIMUM_TRAILER, plan->trailer},
        }};
        for (auto const& [offset, value] : sizes)
        {
            done = opened->put(channel.sirm + offset, value);
            if (not done)
            {
                return std::unexpected(done.error());
            }
        }

        auto stream = std::make_unique<UsbStream>(*opened, *plan);
        done = opened->usb().clear_halt(channel.endpoint.address);
        if (done)
        {
            done = opened->put(channel.sirm + bootstrap::SI_CONTROL, 1);
        }
        if (not done)
        {
            return std::unexpected(done.error());
        }
        return stream;
    }
}
