#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <limits>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include "System.h"
#include "kickcam/touptek/Stream.h"
#include "touptek/CameraDevice.h"
#include "touptek/Program.h"
#include "touptek/Settings.h"
#include "usb/Usbfs.h"

// The camera sends runs of bytes, each ended by a short packet: a frame is its payload, then a repeat of its last
// 4 bytes; its size is never a multiple of the packet size. A trigger sends a 4-byte run before its frames. Nothing
// else marks a frame. A short transfer ends a run, so the next transfer starts the next run. When a run is not what
// the queued transfers expect, they are relabelled for frames that follow back to back: the stream is in step again
// once a predicted run end lies past the transfers already queued.
//
// Altair 178C3: the camera drops data in 32 KiB blocks whenever no transfer is queued while it sends, even for a few
// microseconds: transfers are never cancelled while it may send.
namespace kickcam::touptek
{
    namespace
    {
        constexpr std::size_t PACKET = 1024;
        constexpr std::size_t REPEAT = 4;
        constexpr std::size_t SLOTS = 32;
        constexpr std::size_t FRAMES = 16;
        constexpr std::size_t CHUNK_MAX = std::size_t{1} << 20;
        constexpr std::size_t IN_FLIGHT_MIN = 16 * PACKET;
        constexpr std::size_t NO_FRAME = FRAMES;
        constexpr std::size_t UNKNOWN = std::numeric_limits<std::size_t>::max();
        constexpr milliseconds DRAIN_TIMEOUT{1000};
        // Left-over data comes at once after a start; then the camera sends nothing until triggered.
        constexpr milliseconds QUIET{20};

        enum class State : uint8_t
        {
            idle,      // the caller's, or never used
            pending,   // queued by the caller, not yet given to a frame
            in_frame,
            rejected,  // too small: comes back unused from the next wait
        };

        struct Slot
        {
            std::span<uint8_t> buffer;
            State state{State::idle};
            uint64_t order{0}; // when the caller queued it
        };

        struct Transfer
        {
            std::size_t frame;  // whose buffer it writes into, NO_FRAME for an internal one
            std::size_t length;
            std::size_t ends;   // 0: comes back full; n: a run ends in it after n bytes; UNKNOWN: no expectation
            bool busy{false};
        };

        struct InFlight
        {
            Slot* slot{nullptr}; // nullptr: the body goes to the discard buffer
            std::span<uint8_t> tail; // in internal_
            std::size_t submitted{0};
            uint32_t outstanding{0};
            bool lost{false};    // its transfers hold other data: the buffer goes back to the queue once they are reaped
        };

        enum class Phase : uint8_t
        {
            stopped,
            stepping, // a stop or a start: step_ is due at due_, the sequence ends with last_
            flushing, // reads what the camera sends after a start until it is quiet at due_
            running,
            done,     // SingleFrame took its frame: the camera stopped sending, the stop sequence is still due
        };

        Step next(Step step)
        {
            return static_cast<Step>(std::to_underlying(step) + 1);
        }

        class CameraStream final : public Stream, public Acquisition
        {
        public:
            CameraStream(CameraDevice& device, std::size_t in_flight, std::size_t limit)
                : device_{device}
                , usb_{device.usb()}
                , requests_{device.requests()}
                , model_{device.model()}
                , in_flight_{in_flight}
                , limit_{limit}
                , internal_((FRAMES + 1) * PACKET)
            {
                for (std::size_t i = 0; i < FRAMES; ++i)
                {
                    frames_[i].tail = std::span{internal_}.subspan(i * PACKET, PACKET);
                }
                packet_ = std::span{internal_}.subspan(FRAMES * PACKET);
                device_.registers().attach(this);
            }

            ~CameraStream() override
            {
                if (not close())
                {
                    // usbfs copies into these at reap: they must outlive the transfers, which only the device's
                    // closing kills.
                    device_.keep(std::move(internal_));
                    device_.keep(std::move(discard_));
                }
                device_.registers().attach(nullptr);
            }

            void queue(std::span<uint8_t> buffer) override
            {
                assert(not buffer.empty());
                auto const idle = std::ranges::find(slots_, State::idle, &Slot::state);
                assert(idle != slots_.end()); // more buffers queued than SLOTS
                idle->buffer = buffer;
                idle->order = next_order_++;
                idle->state = State::pending;
            }

            result<Frame> wait(nanoseconds timeout) override
            {
                steady_clock::time_point const deadline = later(steady_clock::now(), timeout);
                while (true)
                {
                    if (failed_)
                    {
                        return std::unexpected(std::exchange(failed_, {}));
                    }
                    Slot* rejected = oldest(State::rejected);
                    if (rejected != nullptr)
                    {
                        rejected->state = State::idle;
                        Frame frame{};
                        frame.buffer = rejected->buffer;
                        frame.status = FrameStatus::too_large;
                        frame.host_timestamp = steady_clock::now();
                        return frame;
                    }
                    auto advanced = advance();
                    if (not advanced)
                    {
                        return std::unexpected(advanced.error());
                    }
                    if (phase_ != Phase::running and phase_ != Phase::flushing)
                    {
                        steady_clock::time_point until = deadline;
                        if (phase_ == Phase::stepping)
                        {
                            until = std::min(deadline, due_);
                        }
                        std::this_thread::sleep_until(until);
                        if (steady_clock::now() < deadline)
                        {
                            continue;
                        }
                        return make_unexpected(Errc::timeout);
                    }

                    // Past the deadline only the transfers already queued are reaped: a device faster than the caller
                    // would otherwise hold wait() forever.
                    if (steady_clock::now() < deadline)
                    {
                        auto filled = fill();
                        if (not filled)
                        {
                            return std::unexpected(filled.error());
                        }
                    }
                    steady_clock::time_point until = deadline;
                    if (phase_ == Phase::flushing)
                    {
                        until = std::min(deadline, due_);
                    }
                    auto completion = usb_.reap(until);
                    if (not completion)
                    {
                        if (completion.error() != Errc::timeout)
                        {
                            return std::unexpected(completion.error());
                        }
                        if (steady_clock::now() < deadline)
                        {
                            continue;
                        }
                        auto filled = fill();
                        if (not filled)
                        {
                            return std::unexpected(filled.error());
                        }
                        return make_unexpected(Errc::timeout);
                    }
                    Frame frame{};
                    auto ready = completed(*completion, frame);
                    if (phase_ == Phase::flushing)
                    {
                        unknown_ = true;
                        due_ = steady_clock::now() + QUIET;
                    }
                    if (not ready)
                    {
                        return std::unexpected(ready.error());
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
                auto done = abandon();
                if (not done)
                {
                    return done;
                }
                closed_ = true;
                device_.registers().attach(nullptr);
                return {};
            }

            result<void> start() override
            {
                assert(not acquiring());
                acquired_ = device_.registers().settings();
                if (phase_ == Phase::stepping)
                {
                    last_ = Step::run;
                    return {};
                }
                Step first = Step::halt;
                if (phase_ == Phase::stopped)
                {
                    auto drained = drain();
                    if (not drained)
                    {
                        return drained;
                    }
                    first = Step::begin;
                }
                return begin(first, Step::run);
            }

            result<void> stop() override
            {
                if (phase_ == Phase::stopped)
                {
                    return drain();
                }
                if (phase_ == Phase::stepping and step_ <= Step::stop)
                {
                    last_ = Step::stop;
                    return {};
                }
                return begin(Step::halt, Step::stop);
            }

            result<void> trigger() override
            {
                if (phase_ != Phase::running)
                {
                    return make_unexpected(Errc::busy);
                }
                // The camera is idle between triggered frames: transfers may be cancelled and planned again.
                if (unknown_ or left_ != 0 or (count_ != 0 and frames_[first_].lost))
                {
                    auto done = drain();
                    if (not done)
                    {
                        return done;
                    }
                    packet_next_ = true;
                    auto filled = fill();
                    if (not filled)
                    {
                        return filled;
                    }
                }
                return touptek::trigger(requests_, 1);
            }

            bool acquiring() const override
            {
                return phase_ == Phase::running or phase_ == Phase::flushing or (phase_ == Phase::stepping and last_ == Step::run);
            }

        private:
            Readiness current_readiness() const override
            {
                descriptor_ = usb_.descriptor();
                bool const reading = phase_ == Phase::running or phase_ == Phase::flushing;
                bool const in_flight = reading and queued_ != 0;
                if (not in_flight)
                {
                    descriptor_.fd = -1;
                }
                bool const rejected = std::ranges::find(slots_, State::rejected, &Slot::state) != slots_.end();
                if (failed_ or rejected or (reading and not in_flight))
                {
                    return {{}, steady_clock::time_point::min()};
                }
                steady_clock::time_point due = steady_clock::time_point::max();
                if (phase_ == Phase::stepping or phase_ == Phase::flushing)
                {
                    due = due_;
                }
                return {std::span{&descriptor_, 1}, due};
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

            std::size_t run_size() const
            {
                return payload_ + REPEAT;
            }

            // The transfers of a frame: the body in chunks straight into the caller's buffer, then one packet for
            // the rest of the payload and the repeated bytes.
            std::size_t frame_transfers_size() const
            {
                return body_ + PACKET;
            }

            Transfer& queued(std::size_t i)
            {
                return transfers_[order_[(next_ + i) % order_.size()]];
            }

            result<void> begin(Step first, Step last)
            {
                phase_ = Phase::stepping;
                step_ = first;
                last_ = last;
                due_ = steady_clock::now() + pause_before(first);
                return advance();
            }

            // Runs the steps that are due, and ends a flush once the camera is quiet. A failed step ends the sequence.
            result<void> advance()
            {
                while (true)
                {
                    if (phase_ == Phase::flushing and steady_clock::now() >= due_)
                    {
                        auto done = end_flush();
                        if (not done)
                        {
                            std::ignore = abandon();
                        }
                        return done;
                    }
                    if (phase_ != Phase::stepping or steady_clock::now() < due_)
                    {
                        return {};
                    }
                    auto done = write_step(requests_, model_, device_.registers().settings(), step_);
                    if (not done and step_ > Step::stop)
                    {
                        std::ignore = abandon();
                        return done;
                    }
                    // A stop ends with the transfers cancelled, even after a failed request.
                    if (not done or step_ == Step::stop)
                    {
                        auto drained = drain();
                        if (done)
                        {
                            done = drained;
                        }
                        if (not done)
                        {
                            phase_ = Phase::stopped;
                            return done;
                        }
                    }
                    if (step_ == last_)
                    {
                        if (last_ == Step::stop)
                        {
                            phase_ = Phase::stopped;
                            return {};
                        }
                        auto flushing = begin_flush();
                        if (not flushing)
                        {
                            std::ignore = abandon();
                        }
                        return flushing;
                    }
                    step_ = next(step_);
                    due_ = steady_clock::now() + pause_before(step_);
                }
            }

            // Ends what is under way at once: the stop requests still owed go out without their pause, then the
            // transfers are cancelled.
            result<void> abandon()
            {
                result<void> done{};
                if (phase_ != Phase::stopped)
                {
                    Step owed = Step::halt;
                    if (phase_ == Phase::stepping and step_ <= Step::stop)
                    {
                        owed = step_;
                    }
                    phase_ = Phase::stopped;
                    for (Step step = owed; done and step <= Step::stop; step = next(step))
                    {
                        done = write_step(requests_, model_, device_.registers().settings(), step);
                    }
                }
                auto drained = drain();
                if (not done)
                {
                    return done;
                }
                return drained;
            }

            // Nothing is in flight. The camera may now send data left from an earlier stream: it is read until the
            // camera is quiet.
            result<void> begin_flush()
            {
                payload_ = payload_size(model_, acquired_);
                body_ = payload_ / PACKET * PACKET;
                budget_ = in_flight_;
                if (budget_ == 0)
                {
                    budget_ = std::max(IN_FLIGHT_MIN, 2 * (body_ + PACKET));
                    if (limit_ != 0)
                    {
                        budget_ = std::min(budget_, limit_ / 2);
                    }
                }
                chunk_ = std::clamp(budget_ / 4 / PACKET * PACKET, PACKET, CHUNK_MAX);
                discard_.resize(chunk_);
                framed_ = false;
                planning_ = true;
                phase_ = Phase::flushing;
                unknown_ = true;
                due_ = steady_clock::now() + QUIET;
                return fill();
            }

            // Plans from a run start, then lets the frames out.
            result<void> end_flush()
            {
                auto done = drain();
                if (not done)
                {
                    return done;
                }
                phase_ = Phase::running;
                packet_next_ = true;
                done = fill();
                if (done and not acquired_.triggered)
                {
                    uint16_t frames = CONTINUOUS;
                    if (acquired_.single_frame)
                    {
                        frames = 1;
                    }
                    done = touptek::trigger(requests_, frames);
                }
                return done;
            }

            // Cancels the transfers and gives the buffers of unfinished frames back to the queue; the next byte is
            // taken as a run start. Only while the camera sends nothing: it drops data once no transfer is queued.
            // On failure the transfers not reaped keep their buffers: usbfs may still write into them at a later reap.
            result<void> drain()
            {
                for (std::size_t i = 0; i < queued_; ++i)
                {
                    usb_.discard(order_[(next_ + i) % order_.size()]);
                }
                steady_clock::time_point const deadline = steady_clock::now() + DRAIN_TIMEOUT;
                while (queued_ != 0)
                {
                    auto completion = usb_.reap(deadline);
                    if (not completion)
                    {
                        return std::unexpected(completion.error());
                    }
                    transfers_[completion->slot].busy = false;
                    --queued_;
                }
                next_ = 0;
                in_flight_bytes_ = 0;
                for (std::size_t i = 0; i < count_; ++i)
                {
                    InFlight& frame = frames_[(first_ + i) % FRAMES];
                    if (frame.slot != nullptr)
                    {
                        frame.slot->state = State::pending;
                    }
                }
                count_ = 0;
                run_bytes_ = 0;
                left_ = 0;
                unknown_ = false;
                packet_next_ = false;
                return {};
            }

            // Queues transfers in stream order while the in-flight budget allows: the rest of a run the stream lost
            // step with, else the runs the acquisition mode expects.
            result<void> fill()
            {
                while (queued_ < order_.size())
                {
                    if (unknown_ or left_ != 0)
                    {
                        std::size_t length = chunk_;
                        std::size_t ends = UNKNOWN;
                        if (not unknown_)
                        {
                            length = std::min(chunk_, (left_ + PACKET) / PACKET * PACKET);
                            ends = 0;
                            if (length > left_)
                            {
                                ends = left_;
                            }
                        }
                        if (not room(length))
                        {
                            return {};
                        }
                        auto done = submit(NO_FRAME, std::span{discard_}.first(length), ends);
                        if (not done)
                        {
                            return done;
                        }
                        if (not unknown_)
                        {
                            left_ -= std::min(left_, length);
                        }
                        continue;
                    }
                    if (packet_next_)
                    {
                        if (not room(PACKET))
                        {
                            return {};
                        }
                        auto done = submit(NO_FRAME, packet_, REPEAT);
                        if (not done)
                        {
                            return done;
                        }
                        packet_next_ = false;
                        continue;
                    }

                    InFlight const& last = frames_[(first_ + count_ + FRAMES - 1) % FRAMES];
                    bool const fresh = count_ == 0 or last.lost or last.submitted == frame_transfers_size();
                    if (fresh and (count_ == FRAMES or not planning_))
                    {
                        return {};
                    }
                    std::size_t submitted = 0;
                    if (not fresh)
                    {
                        submitted = frames_[(first_ + count_ - 1) % FRAMES].submitted;
                    }
                    std::size_t length = PACKET;
                    std::size_t ends = run_size() - body_;
                    if (submitted < body_)
                    {
                        length = std::min(chunk_, body_ - submitted);
                        ends = 0;
                    }
                    if (not room(length))
                    {
                        return {};
                    }

                    if (fresh)
                    {
                        Slot* const taken = take_buffer();
                        // Reading ahead into the discard buffer would drop frames a buffer queued soon could take.
                        if (taken == nullptr and count_ > 0)
                        {
                            return {};
                        }
                        InFlight& opened = frames_[(first_ + count_) % FRAMES];
                        opened.slot = taken;
                        opened.submitted = 0;
                        opened.outstanding = 0;
                        opened.lost = false;
                        ++count_;
                    }
                    std::size_t const index = (first_ + count_ - 1) % FRAMES;
                    InFlight& frame = frames_[index];
                    std::span<uint8_t> destination = frame.tail;
                    if (submitted < body_)
                    {
                        destination = std::span{discard_}.first(length);
                        if (frame.slot != nullptr)
                        {
                            destination = frame.slot->buffer.subspan(submitted, length);
                        }
                    }
                    auto done = submit(index, destination, ends);
                    if (not done)
                    {
                        return done;
                    }
                    frame.submitted += length;
                    ++frame.outstanding;
                    if (frame.submitted == frame_transfers_size())
                    {
                        planning_ = not acquired_.single_frame;
                        packet_next_ = acquired_.triggered;
                    }
                }
                return {};
            }

            bool room(std::size_t length) const
            {
                return in_flight_bytes_ == 0 or in_flight_bytes_ + length <= budget_;
            }

            result<void> submit(std::size_t frame, std::span<uint8_t> destination, std::size_t ends)
            {
                auto const free = std::ranges::find(transfers_, false, &Transfer::busy);
                assert(free != transfers_.end());
                std::size_t const slot = static_cast<std::size_t>(free - transfers_.begin());
                auto done = usb_.submit(slot, ENDPOINT, destination);
                if (not done)
                {
                    return done;
                }
                *free = Transfer{frame, destination.size(), ends, true};
                order_[(next_ + queued_) % order_.size()] = slot;
                ++queued_;
                in_flight_bytes_ += destination.size();
                return {};
            }

            // The oldest queued buffer that holds the payload; smaller ones are rejected on the way.
            Slot* take_buffer()
            {
                while (true)
                {
                    Slot* slot = oldest(State::pending);
                    if (slot == nullptr)
                    {
                        return nullptr;
                    }
                    if (slot->buffer.size() >= payload_)
                    {
                        slot->state = State::in_frame;
                        return slot;
                    }
                    slot->state = State::rejected;
                }
            }

            // True when frame holds a frame for the caller.
            result<bool> completed(usb::Completion const& completion, Frame& frame)
            {
                // Transfers finish in order.
                assert(queued_ != 0 and completion.slot == order_[next_]);
                Transfer& transfer = transfers_[completion.slot];
                transfer.busy = false;
                next_ = (next_ + 1) % order_.size();
                --queued_;
                in_flight_bytes_ -= transfer.length;
                InFlight* owner = nullptr;
                if (transfer.frame != NO_FRAME)
                {
                    owner = &frames_[transfer.frame];
                    --owner->outstanding;
                }

                if (completion.error != 0)
                {
                    // The data the transfer carried is gone: the run it belongs to cannot be told apart.
                    run_bytes_ = std::max(run_bytes_, run_size());
                    relabel(false);
                    release();
                    return std::unexpected(usb::usb_error(completion.error));
                }

                bool const short_packet = completion.length < transfer.length;
                run_bytes_ += completion.length;
                std::size_t const run = run_bytes_;
                if (short_packet)
                {
                    run_bytes_ = 0;
                }
                bool expected = not short_packet;
                if (transfer.ends == UNKNOWN)
                {
                    expected = true;
                }
                else if (transfer.ends != 0)
                {
                    expected = short_packet and completion.length == transfer.ends;
                }

                bool const delivered = expected and owner != nullptr and not owner->lost and transfer.ends != 0;
                if (delivered)
                {
                    framed_ = true;
                }
                if (short_packet and run > REPEAT and framed_)
                {
                    ++block_id_;
                }
                if (not expected or (transfer.ends == UNKNOWN and short_packet))
                {
                    relabel(short_packet);
                }
                release();
                if (not delivered)
                {
                    return false;
                }
                return finish(*owner, frame);
            }

            // The queued transfers expected other data: they are given the runs of frames sent back to back, from the
            // run start that follows a short transfer, else from the start of the run under way.
            void relabel(bool run_start)
            {
                // The camera sends nothing after a single frame.
                if (acquired_.single_frame and count_ != 0)
                {
                    phase_ = Phase::done;
                }
                for (std::size_t i = 0; i < count_; ++i)
                {
                    frames_[(first_ + i) % FRAMES].lost = true;
                }
                packet_next_ = false;
                std::size_t covered = run_bytes_;
                if (run_start)
                {
                    covered = 0;
                }
                unknown_ = covered >= run_size();
                for (std::size_t i = 0; i < queued_; ++i)
                {
                    Transfer& transfer = queued(i);
                    if (unknown_)
                    {
                        transfer.ends = UNKNOWN;
                        continue;
                    }
                    std::size_t const rest = run_size() - covered;
                    transfer.ends = 0;
                    covered += transfer.length;
                    if (transfer.length > rest)
                    {
                        transfer.ends = rest;
                        covered = 0;
                    }
                }
                left_ = 0;
                if (not unknown_ and covered != 0)
                {
                    left_ = run_size() - covered;
                }
            }

            // Gives the buffers of lost frames back to the queue once nothing writes into them.
            void release()
            {
                while (count_ != 0 and frames_[first_].lost and frames_[first_].outstanding == 0)
                {
                    InFlight& frame = frames_[first_];
                    if (frame.slot != nullptr)
                    {
                        frame.slot->state = State::pending;
                    }
                    first_ = (first_ + 1) % FRAMES;
                    --count_;
                }
            }

            bool finish(InFlight& done, Frame& frame)
            {
                assert(&done == &frames_[first_] and done.outstanding == 0);
                Slot* const slot = done.slot;
                first_ = (first_ + 1) % FRAMES;
                --count_;
                if (acquired_.single_frame)
                {
                    phase_ = Phase::done;
                    auto drained = drain();
                    if (not drained)
                    {
                        failed_ = drained.error();
                    }
                }
                if (slot == nullptr)
                {
                    return false;
                }
                std::span<uint8_t> const buffer = slot->buffer;
                std::memcpy(buffer.data() + body_, done.tail.data(), payload_ - body_);
                slot->state = State::idle;
                frame = Frame{};
                frame.buffer = buffer;
                frame.size = payload_;
                frame.status = FrameStatus::complete;
                frame.block_id = block_id_;
                frame.pixel_format = acquired_.pixel_format;
                frame.width = acquired_.width;
                frame.height = acquired_.height;
                frame.offset_x = acquired_.offset_x;
                frame.offset_y = acquired_.offset_y;
                frame.host_timestamp = steady_clock::now();
                return true;
            }

            CameraDevice& device_;
            usb::Usb& usb_;
            mutable pollfd descriptor_{};
            VendorRequests& requests_;
            Model const& model_;
            std::size_t in_flight_; // 0: derived from the frame size at start
            std::size_t limit_;
            std::size_t budget_{0};
            std::size_t chunk_{0};
            std::vector<uint8_t> discard_; // behind every body transfer of a dropped frame, and the runs skipped
            std::vector<uint8_t> internal_; // the tail of every frame in flight, then the packet a trigger sends
            std::span<uint8_t> packet_;

            std::array<Slot, SLOTS> slots_{};
            uint64_t next_order_{0};
            std::array<InFlight, FRAMES> frames_{};
            std::size_t first_{0};
            std::size_t count_{0};
            std::array<Transfer, usb::Usb::SLOTS> transfers_{};
            std::array<std::size_t, usb::Usb::SLOTS> order_{}; // the transfers' slots in the order they were queued
            std::size_t next_{0};
            std::size_t queued_{0};
            std::size_t in_flight_bytes_{0};

            Settings acquired_{};
            std::size_t payload_{0};
            std::size_t body_{0};       // the payload bytes received straight into the caller's buffer
            std::size_t run_bytes_{0};  // received since the last short transfer
            std::size_t left_{0};       // bytes still to queue for the run the stream lost step with
            bool unknown_{false};       // inside a run of unknown size: queue until a short transfer ends it
            bool packet_next_{false};   // the next run is the 4 bytes a trigger sends
            bool planning_{false};      // more frames are expected
            bool framed_{false};        // a frame came since the start
            Phase phase_{Phase::stopped};
            Step step_{Step::halt};
            Step last_{Step::halt};
            steady_clock::time_point due_{};
            uint64_t block_id_{0};
            std::error_code failed_{};  // after a frame was delivered: comes from the next wait
            bool closed_{false};
        };
    }

    result<std::unique_ptr<Stream>> open_stream(Device& device, StreamOptions options, std::size_t limit)
    {
        auto* camera = dynamic_cast<CameraDevice*>(&device);
        assert(camera != nullptr);
        assert(not camera->registers().attached());
        if (camera->stranded())
        {
            return make_unexpected(Errc::not_available);
        }
        if (options.in_flight != 0 and options.in_flight < IN_FLIGHT_MIN)
        {
            return make_unexpected(Errc::out_of_range);
        }
        if (limit != 0 and options.in_flight >= limit)
        {
            return std::unexpected(std::make_error_code(std::errc::not_enough_memory));
        }
        return std::make_unique<CameraStream>(*camera, options.in_flight, limit);
    }

    result<std::unique_ptr<Stream>> Stream::open(Device& device, StreamOptions options)
    {
        return open_stream(device, options, usb::usbfs_limit());
    }
}
