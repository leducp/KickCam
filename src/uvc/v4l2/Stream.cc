#include <poll.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cerrno>
#include <cstring>
#include <tuple>
#include <utility>

#include "System.h"
#include "kickcam/Error.h"
#include "kickcam/uvc/Stream.h"
#include "uvc/Registers.h"
#include "uvc/v4l2/Mapping.h"
#include "uvc/v4l2/Node.h"
#include "uvc/v4l2/Stream.h"

namespace kickcam::uvc::v4l2
{
    namespace
    {
        constexpr std::size_t SLOTS = 32;
        constexpr uint32_t MAPPED_BUFFERS = 4;

        // How far the arm64 system counter runs ahead of CLOCK_MONOTONIC.
        nanoseconds counter_ahead()
        {
#if defined(__aarch64__)
            uint64_t ticks;
            uint64_t frequency;
            asm volatile("isb; mrs %0, cntvct_el0" : "=r" (ticks));
            asm volatile("mrs %0, cntfrq_el0" : "=r" (frequency));
            nanoseconds const counter = seconds{ticks / frequency} + nanoseconds{ticks % frequency * 1'000'000'000 / frequency};
            return counter - steady_clock::now().time_since_epoch();
#else
            return 0ns;
#endif
        }

        enum class State : uint8_t
        {
            idle,      // the caller's, or never used
            pending,   // queued by the caller, not yet given to the driver
            in_driver,
            rejected,  // comes back unused from the next wait, with its status
        };

        // V4L2 maps a caller buffer once per slot index. Giving that index a different buffer forces a new mapping.
        struct Slot
        {
            std::span<uint8_t> buffer;
            State state{State::idle};
            FrameStatus status{FrameStatus::complete};
            uint64_t order{0}; // when the caller queued it
            steady_clock::time_point queued{};
        };

        class NodeStream final : public Stream, public VirtualRegisters::Acquisition
        {
        public:
            NodeStream(Node& node, bool copy)
                : node_{node}
                , fd_{node.fd()}
                , copy_{copy}
            {
                node_.registers().attach(this);
            }

            ~NodeStream() override
            {
                if (not closed_)
                {
                    std::ignore = close();
                    node_.registers().attach(nullptr);
                }
            }

            void queue(std::span<uint8_t> buffer) override
            {
                assert(not buffer.empty());
                Slot* slot = idle_slot(buffer);
                assert(slot != nullptr);
                slot->buffer = buffer;
                slot->order = next_order_++;
                slot->queued = steady_clock::now();
                slot->state = State::pending;
                if (streaming_ and not copy_)
                {
                    auto fed = feed();
                    if (not fed and refused(fed.error()))
                    {
                        fed = copy_instead();
                    }
                    if (not fed and not failed_.code)
                    {
                        failed_ = fed.error();
                    }
                }
            }

            result<Frame> next_frame(nanoseconds timeout) override
            {
                steady_clock::time_point const deadline = later(steady_clock::now(), timeout);
                uint32_t dropped = 0;
                bool poll_failed = false;
                while (true)
                {
                    if (failed_.code)
                    {
                        return std::unexpected(std::exchange(failed_, {}));
                    }
                    Slot* rejected = oldest(State::rejected);
                    if (rejected != nullptr)
                    {
                        rejected->state = State::idle;
                        Frame frame{};
                        frame.buffer = rejected->buffer;
                        frame.status = rejected->status;
                        frame.host_timestamp = steady_clock::now();
                        return frame;
                    }

                    // Without a buffer in the driver, poll would fail at once.
                    if (not streaming_ or (not copy_ and oldest(State::in_driver) == nullptr))
                    {
                        return make_unexpected(Errc::timeout);
                    }

                    v4l2_buffer dequeued{};
                    dequeued.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
                    dequeued.memory = memory();
                    auto done = io(fd_, VIDIOC_DQBUF, &dequeued);
                    if (done)
                    {
                        if (not copy_)
                        {
                            assert(dequeued.index < SLOTS);
                            Slot& slot = slots_[dequeued.index];
                            slot.state = State::idle;
                            Frame frame = frame_in(dequeued, slot.buffer);
                            fit(frame, slot.buffer.size());
                            frame = delivered(frame);
                            auto fed = feed();
                            if (not fed and not failed_.code)
                            {
                                failed_ = fed.error();
                            }
                            return frame;
                        }
                        Slot* slot = oldest(State::pending);
                        Frame frame{};
                        if (slot != nullptr)
                        {
                            frame = frame_in(dequeued, slot->buffer);
                        }
                        // Prequeued driver buffers can capture frames before the caller queues a buffer.
                        bool const stamped = frame.capture_timestamp != steady_clock::time_point{};
                        if (slot == nullptr or (stamped and frame.capture_timestamp < slot->queued))
                        {
                            auto requeued = requeue(dequeued);
                            if (not requeued)
                            {
                                return std::unexpected(requeued.error());
                            }
                            ++dropped;
                            ++frames_dropped_;
                            if (steady_clock::now() >= deadline and dropped >= buffers_)
                            {
                                return make_unexpected(Errc::timeout);
                            }
                            continue;
                        }
                        fit(frame, std::min(slot->buffer.size(), mapped_[dequeued.index].size()));
                        std::memcpy(slot->buffer.data(), mapped_[dequeued.index].data(), frame.size);
                        slot->state = State::idle;
                        auto requeued = requeue(dequeued);
                        if (not requeued)
                        {
                            failed_ = requeued.error();
                        }
                        return delivered(frame);
                    }

                    if (done.error() == std::errc::no_such_device)
                    {
                        return make_unexpected(Errc::device_lost);
                    }
                    if (done.error() != std::errc::resource_unavailable_try_again)
                    {
                        return std::unexpected(done.error());
                    }
                    if (poll_failed)
                    {
                        return make_unexpected(Errc::device_error);
                    }
                    nanoseconds const left = deadline - steady_clock::now();
                    if (left <= 0ns)
                    {
                        return make_unexpected(Errc::timeout);
                    }
                    pollfd descriptor{fd_, POLLIN, 0};
                    timespec const limit = timespec_of(left);
                    int const ready = ::ppoll(&descriptor, 1, &limit, nullptr);
                    if (ready < 0 and errno != EINTR)
                    {
                        return last_error();
                    }
                    poll_failed = ready > 0 and (descriptor.revents & POLLIN) == 0;
                }
            }

            result<void> close() override
            {
                if (closed_)
                {
                    return {};
                }
                if (streaming_)
                {
                    auto done = stream_off();
                    if (not done)
                    {
                        return done;
                    }
                }
                else if (node_.holds_buffers())
                {
                    auto done = release();
                    if (not done)
                    {
                        return done;
                    }
                }
                node_.registers().attach(nullptr);
                closed_ = true;
                return {};
            }

            StreamStatus current_status() const override
            {
                StreamStatus status{.frames_dropped = frames_dropped_};
                if (copy_)
                {
                    status.capture_mode = CaptureMode::copy;
                }
                return status;
            }

            result<void> start() override
            {
                bool const held = node_.holds_buffers();
                auto started = stream_on();
                if (not started and not held)
                {
                    return std::unexpected(map(node_.owner(started.error().code), Errc::not_writable));
                }
                return mapped(started, Errc::not_writable);
            }

            result<void> stop() override
            {
                if (not streaming_)
                {
                    return {};
                }
                return mapped(stream_off(), Errc::not_writable);
            }

            bool acquiring() const override
            {
                return streaming_;
            }

        private:
            result<void> stream_on()
            {
                v4l2_format format{};
                format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
                auto done = io(fd_, VIDIOC_G_FMT, &format);
                if (not done)
                {
                    return done;
                }
                format_ = format.fmt.pix;

                v4l2_requestbuffers request{};
                request.count = SLOTS;
                if (copy_)
                {
                    request.count = MAPPED_BUFFERS;
                }
                request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
                request.memory = memory();
                done = io(fd_, VIDIOC_REQBUFS, &request);
                if (not done)
                {
                    return done;
                }
                node_.hold_buffers(true);
                buffers_ = std::min<uint32_t>(request.count, SLOTS);
                if (copy_)
                {
                    buffers_ = std::min(request.count, MAPPED_BUFFERS);
                    done = mapped_.map(fd_, V4L2_BUF_TYPE_VIDEO_CAPTURE, buffers_);
                }
                else
                {
                    done = feed();
                    if (not done and refused(done.error()))
                    {
                        return copy_instead();
                    }
                }
                if (done)
                {
                    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
                    done = io(fd_, VIDIOC_STREAMON, &type);
                }
                if (not done)
                {
                    std::ignore = release();
                    return done;
                }
                streaming_ = true;
                last_block_id_ = 0;
                return {};
            }

            // The driver may write until STREAMOFF succeeds or the device is unplugged.
            result<void> stream_off()
            {
                int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
                auto stopped = io(fd_, VIDIOC_STREAMOFF, &type);
                if (not stopped and stopped.error() != std::errc::no_such_device)
                {
                    return stopped;
                }
                streaming_ = false;
                return release();
            }

            // A stopped or bufferless node polls ready immediately. Omit its descriptor until it can deliver a frame.
            Readiness current_readiness() const override
            {
                descriptor_.fd = -1;
                if (failed_.code or std::ranges::find(slots_, State::rejected, &Slot::state) != slots_.end())
                {
                    return {{}, steady_clock::time_point::min()};
                }
                if (streaming_ and (copy_ or std::ranges::find(slots_, State::in_driver, &Slot::state) != slots_.end()))
                {
                    descriptor_.fd = fd_;
                }
                return {std::span{&descriptor_, 1}};
            }

            uint32_t memory() const
            {
                if (copy_)
                {
                    return V4L2_MEMORY_MMAP;
                }
                return V4L2_MEMORY_USERPTR;
            }

            Slot* idle_slot(std::span<uint8_t> buffer)
            {
                Slot* found = nullptr;
                for (Slot& slot : slots_)
                {
                    if (slot.state != State::idle)
                    {
                        continue;
                    }
                    if (slot.buffer.data() == buffer.data() and slot.buffer.size() == buffer.size())
                    {
                        return &slot;
                    }
                    if (found == nullptr or (slot.buffer.empty() and not found->buffer.empty()))
                    {
                        found = &slot;
                    }
                }
                return found;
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

            void reject(Slot& slot, FrameStatus status)
            {
                slot.state = State::rejected;
                slot.status = status;
            }

            // tegra-video (Jetson Thor, L4T R39.2) refuses user pointers not 64-byte aligned.
            bool refused(Error const& error) const
            {
                return not accepted_ and (error == std::errc::invalid_argument or error == std::errc::bad_address);
            }

            result<void> copy_instead()
            {
                result<void> done;
                if (streaming_)
                {
                    done = stream_off();
                }
                else
                {
                    done = release();
                }
                if (not done)
                {
                    return done;
                }
                copy_ = true;
                return stream_on();
            }

            // Queue oldest first. A slot outside the driver's index range must wait for an available lower index.
            result<void> feed()
            {
                for (Slot* slot = oldest(State::pending); slot != nullptr; slot = oldest(State::pending))
                {
                    if (static_cast<uint32_t>(slot - slots_.data()) >= buffers_)
                    {
                        std::span<Slot> const usable = std::span{slots_}.first(buffers_);
                        auto const free = std::ranges::find(usable, State::idle, &Slot::state);
                        if (free == usable.end())
                        {
                            return {};
                        }
                        *free = *slot;
                        *slot = Slot{};
                        slot = &*free;
                    }
                    auto given = give(*slot);
                    if (not given)
                    {
                        return given;
                    }
                }
                return {};
            }

            result<void> give(Slot& slot)
            {
                auto const index = static_cast<uint32_t>(&slot - slots_.data());
                if (slot.buffer.size() < format_.sizeimage)
                {
                    reject(slot, FrameStatus::too_large);
                    return {};
                }
                v4l2_buffer buffer{};
                buffer.index = index;
                buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
                buffer.memory = V4L2_MEMORY_USERPTR;
                buffer.m.userptr = reinterpret_cast<unsigned long>(slot.buffer.data());
                buffer.length = static_cast<uint32_t>(slot.buffer.size());
                auto queued = requeue(buffer);
                if (not queued)
                {
                    // Left pending, a refused buffer would block every later one.
                    if (queued.error() == Errc::device_lost or refused(queued.error()))
                    {
                        return queued;
                    }
                    reject(slot, FrameStatus::aborted);
                    if (not failed_.code)
                    {
                        failed_ = queued.error();
                    }
                    return {};
                }
                accepted_ = true;
                slot.state = State::in_driver;
                return {};
            }

            result<void> release()
            {
                for (Slot& slot : slots_)
                {
                    if (slot.state == State::in_driver)
                    {
                        slot.state = State::pending;
                    }
                }
                mapped_.unmap();
                buffers_ = 0;
                v4l2_requestbuffers request{};
                request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
                request.memory = memory();
                auto done = io(fd_, VIDIOC_REQBUFS, &request);
                if (done)
                {
                    node_.hold_buffers(false);
                }
                return done;
            }

            result<void> requeue(v4l2_buffer& buffer)
            {
                auto done = io(fd_, VIDIOC_QBUF, &buffer);
                if (not done and done.error() == std::errc::no_such_device)
                {
                    return make_unexpected(Errc::device_lost);
                }
                return done;
            }

            // tegra-video on Jetson Thor (L4T R39.2) labels system-counter timestamps monotonic. They run about 18 s
            // ahead.
            Frame frame_in(v4l2_buffer const& dequeued, std::span<uint8_t> buffer) const
            {
                Frame frame = frame_of(dequeued, format_, node_.driver(), buffer, last_block_id_);
                if (node_.driver() == Driver::tegra and frame.capture_timestamp != steady_clock::time_point{})
                {
                    frame.capture_timestamp -= counter_ahead();
                }
                return frame;
            }

            static void fit(Frame& frame, std::size_t room)
            {
                if (frame.size > room)
                {
                    frame.size = room;
                    frame.status = FrameStatus::too_large;
                }
            }

            Frame delivered(Frame frame)
            {
                frame.host_timestamp = steady_clock::now();
                last_block_id_ = frame.block_id;
                auto applied = node_.frames_flow();
                if (not applied and not failed_.code)
                {
                    failed_ = map(applied.error().code, Errc::not_writable);
                }
                return frame;
            }

            Node& node_;
            int fd_;
            mutable pollfd descriptor_{-1, POLLIN, 0};
            bool copy_;
            bool streaming_{false};
            bool closed_{false};
            bool accepted_{false};
            std::array<Slot, SLOTS> slots_{};
            MappedBuffers mapped_;
            uint32_t buffers_{0};
            uint64_t next_order_{0};
            uint64_t last_block_id_{0};
            uint64_t frames_dropped_{0};
            v4l2_pix_format format_{};
            Error failed_{}; // after a frame was delivered: comes from the next wait
        };
    }

    result<std::unique_ptr<Stream>> open_stream(Device& device, CaptureMode mode)
    {
        auto* node = dynamic_cast<Node*>(&device);
        assert(node != nullptr);
        assert(node->registers().acquisition() == nullptr);

        v4l2_requestbuffers request{};
        request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        request.memory = V4L2_MEMORY_USERPTR;
        auto supported = io(node->fd(), VIDIOC_REQBUFS, &request);
        if (not supported)
        {
            if (supported.error() == std::errc::device_or_resource_busy)
            {
                return make_unexpected(Errc::access_denied);
            }
            if (supported.error() == std::errc::no_such_device)
            {
                return make_unexpected(Errc::device_lost);
            }
            if (supported.error() != std::errc::invalid_argument)
            {
                return std::unexpected(supported.error());
            }
            mode = CaptureMode::copy;
        }
        return std::make_unique<NodeStream>(*node, mode == CaptureMode::copy);
    }
}

namespace kickcam::uvc
{
    result<std::unique_ptr<Stream>> Stream::open(Device& device)
    {
        return v4l2::open_stream(device, CaptureMode::zero_copy);
    }
}
