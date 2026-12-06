#include <algorithm>
#include <array>
#include <cassert>
#include <charconv>
#include <cstring>
#include <thread>
#include <tuple>
#include <vector>

#include "SysfsAttribute.h"
#include "kickcam/playerone/Stream.h"
#include "playerone/CameraDevice.h"
#include "playerone/Framing.h"
#include "playerone/Program.h"
#include "playerone/Settings.h"

namespace kickcam::playerone
{
    namespace
    {
        constexpr std::size_t SLOTS = 32;
        constexpr std::size_t FRAMES = 16;
        constexpr std::size_t CHUNK_MAX = std::size_t{1} << 20;
        constexpr std::size_t IN_FLIGHT_MIN = 16 * PACKET;
        constexpr milliseconds ARM_DELAY{30};
        constexpr milliseconds DRAIN_TIMEOUT{1000};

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
            std::size_t frame;
            std::size_t length;
            bool busy{false};
        };

        struct InFlight
        {
            Slot* slot{nullptr}; // nullptr: the middle goes to the discard buffer
            std::array<uint8_t, HEAD> head{};
            std::array<uint8_t, TAIL_MAX> tail{};
            std::size_t submitted{0};
            uint32_t outstanding{0};
        };

        enum class Phase : uint8_t
        {
            stopped,
            arming,  // the sensor wakes; go_at_ tells when frames may start
            running,
        };

        class CameraStream final : public Stream, public Acquisition
        {
        public:
            CameraStream(CameraDevice& device, std::size_t in_flight)
                : device_{device}
                , usb_{device.usb()}
                , requests_{device.requests()}
                , model_{device.model()}
                , budget_{in_flight}
                , chunk_{std::min(CHUNK_MAX, in_flight / 4 / PACKET * PACKET)}
                , discard_(chunk_)
            {
                device_.registers().attach(this);
            }

            ~CameraStream() override
            {
                std::ignore = close();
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
                steady_clock::time_point const now = steady_clock::now();
                steady_clock::time_point deadline = steady_clock::time_point::max();
                if (timeout < deadline - now)
                {
                    deadline = now + timeout;
                }
                while (true)
                {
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
                    if (phase_ == Phase::stopped)
                    {
                        std::this_thread::sleep_until(deadline);
                        return make_unexpected(Errc::timeout);
                    }

                    auto stepped = run_schedule();
                    if (not stepped)
                    {
                        return std::unexpected(stepped.error());
                    }
                    if (*stepped)
                    {
                        continue;
                    }
                    // Past the deadline only the transfers already queued are reaped: a device faster than the caller
                    // would otherwise hold wait() forever.
                    bool const late = steady_clock::now() >= deadline;
                    if (phase_ == Phase::running and not late)
                    {
                        auto filled = fill();
                        if (not filled)
                        {
                            return std::unexpected(filled.error());
                        }
                    }

                    auto completion = usb_.reap(std::min(deadline, next_step()));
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
                        if (phase_ == Phase::running)
                        {
                            auto filled = fill();
                            if (not filled)
                            {
                                return std::unexpected(filled.error());
                            }
                        }
                        return make_unexpected(Errc::timeout);
                    }
                    Frame frame{};
                    auto ready = completed(*completion, frame);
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
                closed_ = true;
                auto done = halt_now();
                device_.registers().attach(nullptr);
                return done;
            }

            result<void> start() override
            {
                assert(phase_ == Phase::stopped);
                acquired_ = device_.registers().settings();
                auto done = apply(requests_, model_, acquired_);
                if (not done)
                {
                    return done;
                }
                plan_ = plan(payload_size(model_, acquired_));
                long_exposure_ = timing(model_, acquired_).long_exposure;
                exposure_ = duration_cast<nanoseconds>(duration<double, std::micro>{acquired_.exposure});
                return arm_now();
            }

            result<void> stop() override
            {
                return halt_now();
            }

            bool acquiring() const override
            {
                return phase_ != Phase::stopped;
            }

        private:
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

            steady_clock::time_point step_time(int step) const
            {
                switch (step)
                {
                    case 0:  { return t0_ + 3ms; }
                    case 1:  { return t0_ + 105ms; }
                    case 2:  { return t0_ + exposure_ - 1080ms; }
                    default: { return t0_ + exposure_; }
                }
            }

            steady_clock::time_point next_step() const
            {
                if (phase_ == Phase::arming)
                {
                    return go_at_;
                }
                if (phase_ == Phase::running and long_exposure_ and long_step_ < LONG_STEPS)
                {
                    return step_time(long_step_);
                }
                return steady_clock::time_point::max();
            }

            // True when a step ran.
            result<bool> run_schedule()
            {
                if (steady_clock::now() < next_step())
                {
                    return false;
                }
                if (phase_ == Phase::arming)
                {
                    phase_ = Phase::running;
                    counter_ = 0;
                    long_step_ = 0;
                    auto done = fill();
                    if (done)
                    {
                        done = go(requests_);
                    }
                    t0_ = steady_clock::now();
                    if (not done)
                    {
                        return std::unexpected(done.error());
                    }
                    return true;
                }
                auto done = long_step(requests_, long_step_);
                ++long_step_;
                if (not done)
                {
                    return std::unexpected(done.error());
                }
                return true;
            }

            result<void> arm_now()
            {
                auto done = arm(requests_);
                if (not done)
                {
                    return done;
                }
                phase_ = Phase::arming;
                go_at_ = steady_clock::now() + ARM_DELAY;
                return {};
            }

            result<void> halt_now()
            {
                if (phase_ == Phase::stopped)
                {
                    return {};
                }
                result<void> done{};
                if (phase_ == Phase::running and long_exposure_ and long_step_ < LONG_STEPS)
                {
                    if (long_step_ <= 2)
                    {
                        done = long_step(requests_, 2);
                    }
                    if (done)
                    {
                        done = long_step(requests_, 3);
                    }
                }
                if (done)
                {
                    done = halt(requests_);
                }
                auto drained = drain();
                phase_ = Phase::stopped;
                if (drained and reset_)
                {
                    reset_ = false;
                    drained = usb_.reset();
                }
                if (not done)
                {
                    return done;
                }
                return drained;
            }

            result<void> restart()
            {
                auto done = halt_now();
                if (not done)
                {
                    return done;
                }
                return arm_now();
            }

            // Cancels the transfers, and gives the buffers of unfinished frames back to the queue.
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
                result<void> done{};
                while (std::ranges::any_of(transfers_, &Transfer::busy))
                {
                    auto completion = usb_.reap(deadline);
                    if (not completion)
                    {
                        done = std::unexpected(completion.error());
                        break;
                    }
                    transfers_[completion->slot].busy = false;
                }
                for (Transfer& transfer : transfers_)
                {
                    transfer.busy = false;
                }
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
                return done;
            }

            std::size_t frame_size() const
            {
                return HEAD + plan_.middle + plan_.tail;
            }

            // Queues transfers in stream order while the in-flight budget allows.
            result<void> fill()
            {
                while (true)
                {
                    auto const free = std::ranges::find(transfers_, false, &Transfer::busy);
                    if (free == transfers_.end())
                    {
                        return {};
                    }
                    bool const fresh = count_ == 0 or frames_[(first_ + count_ - 1) % FRAMES].submitted == frame_size();
                    if (fresh and count_ == FRAMES)
                    {
                        return {};
                    }

                    std::size_t submitted = 0;
                    if (not fresh)
                    {
                        submitted = frames_[(first_ + count_ - 1) % FRAMES].submitted;
                    }
                    std::size_t length = HEAD;
                    if (submitted >= HEAD + plan_.middle)
                    {
                        length = plan_.tail;
                    }
                    else if (submitted >= HEAD)
                    {
                        length = std::min(chunk_, HEAD + plan_.middle - submitted);
                    }
                    if (in_flight_bytes_ > 0 and in_flight_bytes_ + length > budget_)
                    {
                        return {};
                    }

                    if (fresh)
                    {
                        Slot* const slot = take_buffer();
                        // Reading ahead into the discard buffer would drop frames a buffer queued soon could take.
                        if (slot == nullptr and count_ > 0)
                        {
                            return {};
                        }
                        InFlight& opened = frames_[(first_ + count_) % FRAMES];
                        opened.slot = slot;
                        opened.submitted = 0;
                        opened.outstanding = 0;
                        ++count_;
                    }
                    std::size_t const index = (first_ + count_ - 1) % FRAMES;
                    InFlight& frame = frames_[index];
                    uint8_t* destination = frame.head.data();
                    if (submitted >= HEAD + plan_.middle)
                    {
                        destination = frame.tail.data();
                    }
                    else if (submitted >= HEAD)
                    {
                        destination = discard_.data();
                        if (frame.slot != nullptr)
                        {
                            destination = frame.slot->buffer.data() + HEAD_PAYLOAD + (submitted - HEAD);
                        }
                    }
                    std::size_t const slot = static_cast<std::size_t>(free - transfers_.begin());
                    auto done = usb_.submit(slot, ENDPOINT, std::span{destination, length});
                    if (not done)
                    {
                        return done;
                    }
                    *free = Transfer{index, length, true};
                    in_flight_bytes_ += length;
                    frame.submitted += length;
                    ++frame.outstanding;
                }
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
                    if (slot->buffer.size() >= plan_.payload)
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
                Transfer& transfer = transfers_[completion.slot];
                assert(transfer.busy);
                transfer.busy = false;
                in_flight_bytes_ -= transfer.length;
                --frames_[transfer.frame].outstanding;
                // Transfers finish in order: a failed one belongs to the oldest frame.
                if (completion.error != 0 or completion.length != transfer.length)
                {
                    // Saturn-C SQR: after a frame cut short by a long host stall, the next start fails with EPROTO
                    // until the endpoint is reset.
                    reset_ = true;
                    return abort_oldest(frame);
                }

                InFlight& first = frames_[first_];
                if (count_ == 0 or first.submitted != frame_size() or first.outstanding != 0)
                {
                    return false;
                }
                return finish(first, frame);
            }

            // The position in the byte stream is lost: only a new start finds a header again.
            result<bool> abort_oldest(Frame& frame)
            {
                Slot* const slot = frames_[first_].slot;
                first_ = (first_ + 1) % FRAMES;
                --count_;
                ++block_id_;
                auto restarted = restart();
                if (not restarted)
                {
                    return std::unexpected(restarted.error());
                }
                if (slot == nullptr)
                {
                    return false;
                }
                slot->state = State::idle;
                frame = Frame{};
                frame.buffer = slot->buffer;
                frame.status = FrameStatus::aborted;
                frame.block_id = block_id_;
                frame.host_timestamp = steady_clock::now();
                return true;
            }

            result<bool> finish(InFlight& done, Frame& frame)
            {
                std::span<uint8_t const> const tail{done.tail.data(), plan_.tail};
                auto counter = frame_counter(done.head, tail);
                if (not counter)
                {
                    return abort_oldest(frame);
                }
                Slot* const slot = done.slot;
                first_ = (first_ + 1) % FRAMES;
                --count_;

                block_id_ += static_cast<uint8_t>(*counter - counter_) + 1u;
                counter_ = static_cast<uint8_t>(*counter + 1);
                if (slot != nullptr)
                {
                    std::span<uint8_t> const buffer = slot->buffer;
                    std::memcpy(buffer.data(), done.head.data() + HEADER, HEAD_PAYLOAD);
                    std::size_t const last = plan_.tail - TRAILER;
                    std::memcpy(buffer.data() + plan_.payload - last, done.tail.data(), last);
                    slot->state = State::idle;
                    frame = Frame{};
                    frame.buffer = buffer;
                    frame.size = plan_.payload;
                    frame.status = FrameStatus::complete;
                    frame.block_id = block_id_;
                    frame.pixel_format = acquired_.pixel_format;
                    frame.width = acquired_.width;
                    frame.height = acquired_.height;
                    frame.offset_x = acquired_.offset_x;
                    frame.offset_y = acquired_.offset_y;
                    frame.host_timestamp = steady_clock::now();
                }

                result<void> next{};
                if (acquired_.single_frame)
                {
                    next = halt_now();
                }
                else if (long_exposure_)
                {
                    next = restart();
                }
                if (not next)
                {
                    return std::unexpected(next.error());
                }
                return slot != nullptr;
            }

            CameraDevice& device_;
            usb::Usb& usb_;
            Requests& requests_;
            Model const& model_;
            std::size_t budget_;
            std::size_t chunk_;
            std::vector<uint8_t> discard_; // one buffer behind every middle transfer of a dropped frame

            std::array<Slot, SLOTS> slots_{};
            uint64_t next_order_{0};
            std::array<InFlight, FRAMES> frames_{};
            std::size_t first_{0};
            std::size_t count_{0};
            std::array<Transfer, usb::Usb::SLOTS> transfers_{};
            std::size_t in_flight_bytes_{0};

            Settings acquired_{};
            Plan plan_{};
            bool long_exposure_{false};
            nanoseconds exposure_{0};
            Phase phase_{Phase::stopped};
            steady_clock::time_point go_at_{};
            steady_clock::time_point t0_{};
            int long_step_{0};
            uint8_t counter_{0};
            uint64_t block_id_{0};
            bool reset_{false}; // a transfer failed: the endpoint needs a reset once stopped
            bool closed_{false};
        };

        // 0 when the kernel sets no limit.
        std::size_t usbfs_limit()
        {
            std::string const text = attribute("/sys/module/usbcore/parameters/usbfs_memory_mb");
            std::size_t megabytes = 0;
            std::from_chars(text.data(), text.data() + text.size(), megabytes);
            return megabytes << 20;
        }
    }

    result<std::unique_ptr<Stream>> open_stream(Device& device, StreamOptions options, std::size_t limit)
    {
        auto* camera = dynamic_cast<CameraDevice*>(&device);
        assert(camera != nullptr);
        assert(not camera->registers().attached());
        assert(options.in_flight >= IN_FLIGHT_MIN);
        if (limit != 0 and options.in_flight >= limit)
        {
            return std::unexpected(std::make_error_code(std::errc::not_enough_memory));
        }
        return std::make_unique<CameraStream>(*camera, options.in_flight);
    }

    result<std::unique_ptr<Stream>> Stream::open(Device& device, StreamOptions options)
    {
        return open_stream(device, options, usbfs_limit());
    }
}
