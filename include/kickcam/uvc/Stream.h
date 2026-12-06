#ifndef KICKCAM_UVC_STREAM_H
#define KICKCAM_UVC_STREAM_H

#include <memory>

#include "kickcam/Error.h"
#include "kickcam/Stream.h"
#include "kickcam/uvc/Device.h"

namespace kickcam::uvc
{
    // The frames of a source. AcquisitionStart and AcquisitionStop, executed through the features, start and stop
    // the stream; the format features are locked in between. Without an open stream, and after close(),
    // AcquisitionStart fails with Errc::not_available. Buffers stay queued across a stop and a start; up to 32 may be
    // queued at once, more is a misuse. Without a copy, a buffer smaller than PayloadSize comes back unused with
    // FrameStatus::too_large; give the same buffers back, so that the kernel need not map them again. wait() also
    // times out while the acquisition is stopped, and fails with Errc::device_lost once the source is unplugged.
    //
    // close() stops the acquisition; the queued buffers are the caller's again. When the driver refuses to stop,
    // close() fails and the driver keeps the buffers until a later close() succeeds or the device closes. Once it
    // succeeded, close() does nothing.
    class Stream : public kickcam::Stream
    {
    public:
        // At most one stream per device. Fails with Errc::access_denied while another application streams from the
        // source.
        static result<std::unique_ptr<Stream>> open(Device& device);
    };
}

#endif
