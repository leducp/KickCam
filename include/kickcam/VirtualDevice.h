#ifndef KICKCAM_VIRTUAL_DEVICE_H
#define KICKCAM_VIRTUAL_DEVICE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "kickcam/Device.h"
#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/Stream.h"
#include "kickcam/VirtualRegisters.h"
#include "kickcam/camera.h"
#include "kickcam/duration.h"

namespace kickcam
{
    constexpr std::size_t VIRTUAL_QUEUE_MAX = 32;

    class VirtualStream;

    // Use one thread. AcquisitionStart returns Errc::not_available without an open stream.
    // Acquisition locks stream_locked features.
    class VirtualDevice : public Device
    {
    public:
        VirtualDevice(std::string model);
        VirtualDevice(VirtualDevice const&) = delete; // the features capture this
        VirtualDevice& operator=(VirtualDevice const&) = delete;
        ~VirtualDevice() override;

        // Add before xml(). Root lists categories in the order of their first feature. Asserts a new name.
        void add(VirtualFeature feature);

        bool acquiring() const;

        // Copies the payload into the oldest buffer queued on the open stream, truncated with FrameStatus::too_large
        // when it does not fit. Takes the other fields from header and sets buffer, size and host_timestamp. Returns
        // false and drops the frame while stopped, without a free buffer, or once lost. Only a drop for want of a
        // buffer counts in the stream's frames_dropped.
        bool push(std::span<uint8_t const> payload, Frame const& header);

        // Until then, register access, xml() and stream opens return Errc::busy, and ready_at() returns it.
        void busy_until(steady_clock::time_point until);
        // From now on, register access, xml(), stream opens and wait() return Errc::device_lost.
        void lose();
        bool lost() const;

        result<std::string> xml() override;
        steady_clock::time_point ready_at() const override;
        result<void> read(uint64_t address, std::span<uint8_t> data) override;
        result<void> write(uint64_t address, std::span<uint8_t const> data) override;

    private:
        friend class VirtualStream;

        result<void> fault() const;

        std::string model_;
        VirtualRegisters registers_{"Virtual"};
        std::vector<std::string> categories_;
        bool acquiring_{false};
        steady_clock::time_point busy_until_{steady_clock::time_point::min()};
        bool lost_{false};
        VirtualStream* stream_{nullptr};
        // Oldest first: filled_ frames pushed, then the buffers still free, count_ in all.
        std::array<Frame, VIRTUAL_QUEUE_MAX> slots_{};
        std::size_t head_{0};
        std::size_t filled_{0};
        std::size_t count_{0};
    };

    // Queue at most VIRTUAL_QUEUE_MAX buffers. Queued buffers survive stop and restart. wait() returns pushed frames in
    // order and Errc::timeout at once when there is none: only push() adds a frame. close() stops acquisition and
    // releases the queued buffers.
    class VirtualStream final : public Stream, private VirtualRegisters::Acquisition
    {
    public:
        // One stream per device: a second open asserts.
        static result<std::unique_ptr<VirtualStream>> open(VirtualDevice& device);
        VirtualStream(VirtualStream const&) = delete; // the device links the stream by address
        VirtualStream& operator=(VirtualStream const&) = delete;
        ~VirtualStream() override;

        void queue(std::span<uint8_t> buffer) override;
        result<void> close() override;

    private:
        friend class VirtualDevice;

        VirtualStream(VirtualDevice& device);

        result<void> start() override;
        result<void> stop() override;
        bool acquiring() const override;
        result<Frame> next_frame(nanoseconds timeout) override;
        StreamStatus current_status() const override;
        // Due at once while a frame waits or the device is lost.
        Readiness current_readiness() const override;

        VirtualDevice* device_; // nullptr once closed
        uint64_t frames_dropped_{0};
    };

    using VirtualCamera = BasicCamera<VirtualDevice>;
}

#endif
