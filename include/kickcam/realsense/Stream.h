#ifndef KICKCAM_REALSENSE_STREAM_H
#define KICKCAM_REALSENSE_STREAM_H

#include <memory>

#include "kickcam/Error.h"
#include "kickcam/realsense/Device.h"
#include "kickcam/uvc/Stream.h"

namespace kickcam::realsense
{
    // The frames of a source, as uvc::Stream gives them.
    struct Stream
    {
        static result<std::unique_ptr<uvc::Stream>> open(Device& device);
    };
}

#endif
