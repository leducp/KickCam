#ifndef KICKCAM_UVC_STREAM_H
#define KICKCAM_UVC_STREAM_H

#include <memory>

#include "kickcam/Error.h"
#include "kickcam/Stream.h"
#include "kickcam/uvc/Device.h"

namespace kickcam::uvc
{
    // AcquisitionStart and AcquisitionStop control capture and lock format features while running. AcquisitionStart
    // returns Errc::not_available without an open stream or after close(). Queue at most 32 buffers. Queued buffers
    // survive stop and restart. In zero-copy mode, buffers smaller than PayloadSize return unused with
    // FrameStatus::too_large. Requeue the same buffers to reuse kernel mappings.
    //
    // status().capture_mode is zero_copy with V4L2 user pointers, else copy from driver-mapped buffers. Some drivers
    // need aligned user pointers (tegra-video: 64 bytes); page alignment, as FrameBuffer has, is safe. A driver that
    // refuses the first buffer queued in zero-copy mode switches the stream to copy, from AcquisitionStart or, while
    // capturing, from that queue(). A buffer refused later fails the next wait(), and the wait() after returns it
    // unused with FrameStatus::aborted. Only copy mode sees dropped frames: in zero-copy mode the driver drops them
    // unseen and block_id skips.
    //
    // wait() times out while stopped and returns Errc::device_lost after unplugging. close() stops capture and releases
    // queued buffers. If the driver refuses to stop, it keeps the buffers until close() succeeds or the device closes.
    // Further closes after success do nothing.
    //
    // On tegra-video, Gain and ExposureTime take effect only while streaming. Writes before the first frame read back
    // as set. wait() sends them when it returns that frame. The next wait() reports any error.
    class Stream : public kickcam::Stream
    {
    public:
        // One stream per device. Returns Errc::access_denied if another application is streaming from the source.
        static result<std::unique_ptr<Stream>> open(Device& device);
    };
}

#endif
