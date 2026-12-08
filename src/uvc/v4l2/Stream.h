#ifndef KICKCAM_UVC_V4L2_STREAM_H
#define KICKCAM_UVC_V4L2_STREAM_H

#include <memory>

#include "kickcam/Error.h"
#include "kickcam/uvc/Device.h"
#include "kickcam/uvc/Stream.h"

namespace kickcam::uvc::v4l2
{
    // CaptureMode::copy forces driver buffers, as on devices without user pointer support.
    result<std::unique_ptr<Stream>> open_stream(Device& device, CaptureMode mode);
}

#endif
