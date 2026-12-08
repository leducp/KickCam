#ifndef KICKCAM_UVC_V4L2_STREAM_H
#define KICKCAM_UVC_V4L2_STREAM_H

#include <memory>

#include "kickcam/Error.h"
#include "kickcam/uvc/Device.h"
#include "kickcam/uvc/Stream.h"

namespace kickcam::uvc::v4l2
{
    class Stream : public uvc::Stream
    {
    public:
        // True when frames reach the caller's buffers through a copy: when the driver cannot write into them.
        virtual bool copies() const = 0;
    };

    // Enabling copy forces driver buffers, as on devices without user pointer support.
    result<std::unique_ptr<Stream>> open_stream(Device& device, bool copy);
}

#endif
