#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

#include "BufferQueue.h"
#include "System.h"
#include "kickcam/playerone/Stream.h"
#include "playerone/CameraDevice.h"
#include "playerone/Framing.h"
#include "playerone/Program.h"
#include "playerone/Settings.h"
#include "usb/Usbfs.h"

namespace kickcam::playerone
{
    namespace
    {
        constexpr std::size_t FRAMES = 16;
        constexpr milliseconds ARM_DELAY{30};

        struct Transfer
        {
            std::size_t frame;
            std::size_t length;
            bool busy{false};
        };

        struct InFlight
        {
            BufferQueue::Slot* slot{nullptr}; // nullptr: the middle goes to the discard buffer
            std::span<uint8_t> head;
            std::span<uint8_t> tail;
            std::size_t submitted{0};
            uint32_t outstanding{0};
        };

        enum class Phase : uint8_t
        {
            stopped,
            starting,   // the sensor wakes; AcquisitionStart starts frames from go_at_
            arming,     // the same during acquisition, where wait() starts frames
            running,
            restarting, // a restart failed: wait() runs it again from go_at_
        };

        class CameraStream final : public Stream, public VirtualRegisters::Acquisition
        {
        public:
            CameraStream(CameraDevice& device, std::size_t in_flight, std::size_t limit)
                : device_{device}
                , usb_{device.usb()}
                , requests_{device.requests()}
                , model_{device.model()}
                , in_flight_{in_flight}
                , limit_{limit}
                , heads_(FRAMES * (HEAD + TAIL_MAX))
            {
                for (std::size_t i = 0; i < FRAMES; ++i)
                {
                    std::span<uint8_t> const info = std::span{heads_}.subspan(i * (HEAD + TAIL_MAX), HEAD + TAIL_MAX);
                    frames_[i].head = info.first(HEAD);
                    frames_[i].tail = info.subspan(HEAD);
                }
                device_.registers().attach(this);
            }

            ~CameraStream() override
            {
                if (closed_)
                {
                    return;
                }
                if (not close() and std::ranges::any_of(transfers_, &Transfer::busy))
                {
                    // usbfs can still write at reap. Keep the buffers until device close cancels the transfers.
                    usb_.keep(std::move(heads_));
                    usb_.keep(std::move(discard_));
                }
                device_.registers().attach(nullptr);
            }

            void queue(std::span<uint8_t> buffer) override
            {
                buffers_.queue(buffer);
            }

            result<Frame> next_frame(nanoseconds timeout) override
            {
                steady_clock::time_point const deadline = later(steady_clock::now(), timeout);
                while (true)
                {
                    if (failed_.code)
                    {
                        return std::unexpected(std::exchange(failed_, {}));
                    }
                    std::optional<Frame> rejected = buffers_.returned();
                    if (rejected)
                    {
                        return *rejected;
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
                    if (phase_ != Phase::running)
                    {
                        return make_unexpected(Errc::timeout);
                    }
                    if (steady_clock::now() < deadline)
                    {
                        auto filled = fill();
                        if (not filled)
                        {
                            return std::unexpected(filled.error());
                        }
                    }

                    steady_clock::time_point until = std::min(deadline, next_step());
                    if (retry_ > steady_clock::now())
                    {
                        until = std::min(until, retry_);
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
                auto done = halt_now();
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
                if (phase_ == Phase::starting)
                {
                    if (steady_clock::now() < go_at_)
                    {
                        return make_unexpected(Errc::busy);
                    }
                    auto done = go_now();
                    if (not done)
                    {
                        std::ignore = halt_now();
                    }
                    return done;
                }
                assert(phase_ == Phase::stopped);
                auto done = drain();
                if (done)
                {
                    acquired_ = device_.registers().settings();
                    done = apply(requests_, model_, acquired_);
                }
                if (not done)
                {
                    return done;
                }
                plan_ = plan(payload_size(model_, acquired_));
                budget_ = usb::in_flight(in_flight_, frame_size(), limit_);
                chunk_ = std::min(usb::CHUNK_MAX, budget_ / 4 / PACKET * PACKET);
                discard_.resize(chunk_);
                long_exposure_ = timing(model_, acquired_).long_exposure;
                exposure_ = duration_cast<nanoseconds>(duration<double, std::micro>{acquired_.exposure});
                done = arm_now();
                if (not done)
                {
                    return done;
                }
                phase_ = Phase::starting;
                return make_unexpected(Errc::busy);
            }

            result<void> stop() override
            {
                return halt_now();
            }

            bool acquiring() const override
            {
                return phase_ != Phase::stopped;
            }

            steady_clock::time_point ready_at() const override
            {
                return go_at_;
            }

        private:
            StreamStatus current_status() const override
            {
                return {.frames_dropped = frames_dropped_};
            }

            Readiness current_readiness() const override
            {
                descriptor_ = usb_.descriptor();
                bool const in_flight = std::ranges::any_of(transfers_, &Transfer::busy);
                if (phase_ == Phase::stopped or not in_flight)
                {
                    descriptor_.fd = -1;
                }
                if (failed_.code or buffers_.has(BufferQueue::State::returned))
                {
                    return {{}, steady_clock::time_point::min()};
                }
                steady_clock::time_point due = next_step();
                if (phase_ == Phase::running and not in_flight)
                {
                    due = std::min(due, retry_);
                }
                return {std::span{&descriptor_, 1}, due};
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
                if (phase_ == Phase::arming or phase_ == Phase::restarting)
                {
                    return go_at_;
                }
                if (phase_ == Phase::running and long_exposure_ and long_step_ < LONG_STEPS)
                {
                    return step_time(long_step_);
                }
                return steady_clock::time_point::max();
            }

            result<bool> run_schedule()
            {
                if (steady_clock::now() < next_step())
                {
                    return false;
                }
                if (phase_ == Phase::arming)
                {
                    auto done = go_now();
                    if (not done)
                    {
                        return std::unexpected(done.error());
                    }
                    return true;
                }
                if (phase_ == Phase::restarting)
                {
                    auto done = restart();
                    if (not done)
                    {
                        return std::unexpected(done.error());
                    }
                    return true;
                }
                auto done = long_step(requests_, long_step_);
                if (not done)
                {
                    return std::unexpected(done.error());
                }
                ++long_step_;
                return true;
            }

            result<void> go_now()
            {
                counter_ = 0;
                long_step_ = 0;
                auto done = fill();
                if (done)
                {
                    done = go(requests_);
                }
                t0_ = steady_clock::now();
                if (done)
                {
                    phase_ = Phase::running;
                }
                return done;
            }

            result<void> arm_now()
            {
                auto done = arm(requests_);
                if (not done)
                {
                    std::ignore = halt(requests_);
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
                    return drain();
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
                auto halted = halt(requests_);
                if (done)
                {
                    done = halted;
                }
                auto drained = drain();
                phase_ = Phase::stopped;
                if (not done)
                {
                    return done;
                }
                return drained;
            }

            result<void> restart()
            {
                auto done = halt_now();
                if (done)
                {
                    done = arm_now();
                }
                if (not done)
                {
                    phase_ = Phase::restarting;
                    go_at_ = steady_clock::now() + ARM_DELAY;
                }
                return done;
            }

            // Unreaped transfers still own their buffers after cancellation fails. A later reap can write into them.
            result<void> drain()
            {
                for (std::size_t i = 0; i < transfers_.size(); ++i)
                {
                    if (transfers_[i].busy)
                    {
                        usb_.discard(i);
                    }
                }
                steady_clock::time_point const deadline = steady_clock::now() + usb::DRAIN_TIMEOUT;
                while (std::ranges::any_of(transfers_, &Transfer::busy))
                {
                    auto completion = usb_.reap(deadline);
                    if (not completion)
                    {
                        return std::unexpected(completion.error());
                    }
                    transfers_[completion->slot].busy = false;
                }
                in_flight_bytes_ = 0;
                for (std::size_t i = 0; i < count_; ++i)
                {
                    InFlight& frame = frames_[(first_ + i) % FRAMES];
                    if (frame.slot != nullptr)
                    {
                        buffers_.requeue(*frame.slot);
                    }
                }
                count_ = 0;
                if (reset_)
                {
                    auto reset = usb_.reset();
                    if (not reset)
                    {
                        return reset;
                    }
                    reset_ = false;
                }
                return {};
            }

            std::size_t frame_size() const
            {
                return HEAD + plan_.middle + plan_.tail;
            }

            result<void> fill()
            {
                if (steady_clock::now() < retry_)
                {
                    return {};
                }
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
                        BufferQueue::Slot* const slot = buffers_.take(plan_.payload);
                        // Reading ahead into discard storage can drop a frame the next queued buffer could receive.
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
                        // Other processes share the Linux usbfs_memory_mb budget. Space can become available later.
                        if (done.error() == std::errc::not_enough_memory)
                        {
                            retry_ = steady_clock::now() + usb::SUBMIT_RETRY;
                            return {};
                        }
                        return done;
                    }
                    *free = Transfer{index, length, true};
                    in_flight_bytes_ += length;
                    frame.submitted += length;
                    ++frame.outstanding;
                }
            }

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
                    // After a host stall cuts a frame short, the Saturn-C SQR returns EPROTO on restart until the
                    // endpoint is reset.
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

            // Restart to regain frame alignment. Keep the frame buffer until its transfers have been reaped.
            result<bool> abort_oldest(Frame& frame)
            {
                BufferQueue::Slot* const slot = frames_[first_].slot;
                ++block_id_;
                auto restarted = restart();
                if (count_ != 0)
                {
                    return std::unexpected(restarted.error());
                }
                if (not restarted)
                {
                    failed_ = restarted.error();
                }
                if (slot == nullptr)
                {
                    ++frames_dropped_;
                    return false;
                }
                frame = buffers_.unused(*slot, FrameStatus::aborted);
                frame.block_id = block_id_;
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
                BufferQueue::Slot* const slot = done.slot;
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
                    buffers_.release(*slot);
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
                else
                {
                    ++frames_dropped_;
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
                    failed_ = next.error();
                }
                return slot != nullptr;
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
            std::vector<uint8_t> discard_; // one buffer behind every middle transfer of a dropped frame
            std::vector<uint8_t> heads_;   // the head and tail of every frame in flight

            BufferQueue buffers_;
            std::array<InFlight, FRAMES> frames_{};
            std::size_t first_{0};
            std::size_t count_{0};
            std::array<Transfer, usb::Usb::SLOTS> transfers_{};
            std::size_t in_flight_bytes_{0};
            steady_clock::time_point retry_{steady_clock::time_point::min()}; // no submission before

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
            uint64_t frames_dropped_{0};
            bool reset_{false}; // a transfer failed: the endpoint needs a reset once stopped
            Error failed_{}; // after a frame was delivered: comes from the next wait
            bool closed_{false};
        };
    }

    result<std::unique_ptr<Stream>> open_stream(Device& device, StreamOptions options, std::size_t limit)
    {
        auto* camera = dynamic_cast<CameraDevice*>(&device);
        assert(camera != nullptr);
        assert(camera->registers().acquisition() == nullptr);
        if (camera->usb().stranded())
        {
            return make_unexpected(Errc::not_available);
        }
        auto checked = usb::check_in_flight(options.in_flight, limit);
        if (not checked)
        {
            return std::unexpected(checked.error());
        }
        return std::make_unique<CameraStream>(*camera, options.in_flight, limit);
    }

    result<std::unique_ptr<Stream>> Stream::open(Device& device, StreamOptions options)
    {
        return open_stream(device, options, usb::usbfs_limit());
    }
}
