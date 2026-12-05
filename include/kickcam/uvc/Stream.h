#ifndef KICKCAM_UVC_STREAM_H
#define KICKCAM_UVC_STREAM_H

#include <cstdint>
#include <memory>
#include <span>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/duration.h"
#include "kickcam/uvc/Device.h"

namespace kickcam::uvc
{
    // The frames of a source. AcquisitionStart and AcquisitionStop, executed through the features, start and stop
    // the stream; the format features are locked in between. Without an open stream, AcquisitionStart fails with
    // Errc::not_available.
    class Stream
    {
    public:
        virtual ~Stream() = default;

        // The device must outlive the stream; at most one stream per device. Stops the acquisition on destruction.
        // Fails with Errc::access_denied while another application streams from the source.
        static result<std::unique_ptr<Stream>> open(Device& device);

        // The buffer stays the caller's and comes back in a Frame; buffers stay queued across a stop and a start.
        // Up to 32 buffers may be queued at once. Without a copy, a buffer smaller than PayloadSize comes back unused
        // with FrameStatus::too_large; give the same buffers back, so that the kernel need not map them again. With a
        // copy, a frame that finds no queued buffer is dropped.
        virtual void queue(std::span<uint8_t> buffer) = 0;

        // Returns the next frame, in the order the device sent them. Fails with Errc::timeout when none came by the
        // deadline, also while the acquisition is stopped, and with Errc::device_lost once the source is unplugged.
        // Past the deadline it takes only frames already there, so a zero timeout polls without blocking.
        virtual result<Frame> wait(nanoseconds timeout) = 0;

        // Stops the acquisition; AcquisitionStart then fails with Errc::not_available.
        virtual result<void> close() = 0;

        // True when frames reach the caller's buffers through a copy: when the driver cannot write into them.
        virtual bool copies() const = 0;
    };
}

#endif
