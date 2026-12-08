#ifndef KICKCAM_UVC_CAMERA_H
#define KICKCAM_UVC_CAMERA_H

#include "kickcam/camera.h"
#include "kickcam/uvc/Device.h"

namespace kickcam::uvc
{
    // Accepts the same arguments as Device::open.
    using Camera = BasicCamera<Device>;
}

#endif
