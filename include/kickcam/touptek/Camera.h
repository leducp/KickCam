#ifndef KICKCAM_TOUPTEK_CAMERA_H
#define KICKCAM_TOUPTEK_CAMERA_H

#include "kickcam/camera.h"
#include "kickcam/touptek/Device.h"

namespace kickcam::touptek
{
    // Accepts the same arguments as Device::open.
    using Camera = BasicCamera<Device>;
}

#endif
