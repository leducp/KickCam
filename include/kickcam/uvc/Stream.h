#ifndef KICKCAM_UVC_STREAM_H
#define KICKCAM_UVC_STREAM_H

#include <memory>

#include "kickcam/Error.h"
#include "kickcam/Stream.h"
#include "kickcam/uvc/Device.h"

namespace kickcam::uvc
{
    enum class CaptureMode
    {
        zero_copy, // the driver writes into the caller's buffers (V4L2 user pointers)
        copy,      // the driver fills buffers it maps, copied into the caller's: it lacks user pointer support
    };

    // AcquisitionStart and AcquisitionStop control capture and lock format features while running. AcquisitionStart
    // returns Errc::not_available without an open stream or after close(). Queue at most 32 buffers. Queued buffers
    // survive stop and restart. In zero-copy mode, buffers smaller than PayloadSize return unused with
    // FrameStatus::too_large. Requeue the same buffers to reuse kernel mappings.
    //
    // wait() times out while stopped and returns Errc::device_lost after unplugging. close() stops capture and releases
    // queued buffers. If the driver refuses to stop, it keeps the buffers until close() succeeds or the device closes.
    // Further closes after success do nothing.
    //
    // tegra-video sensor controls, such as Gain and ExposureTime, take effect only while the sensor streams. A write made
    // before the first frame since AcquisitionStart is held, read back as written, and sent to the driver when wait()
    // returns that frame. If the driver refuses it, the next wait() returns the error.
    class Stream : public kickcam::Stream
    {
    public:
        // One stream per device. Returns Errc::access_denied if another application is streaming from the source.
        static result<std::unique_ptr<Stream>> open(Device& device);

        virtual CaptureMode capture_mode() const = 0;
    };
}

#endif
