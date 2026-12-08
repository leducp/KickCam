#ifndef KICKCAM_TOUPTEK_CAMERA_H
#define KICKCAM_TOUPTEK_CAMERA_H

#include "kickcam/camera.h"
#include "kickcam/touptek/Device.h"

namespace kickcam::touptek
{
    // open() takes what Device::open takes.
    using Camera = BasicCamera<Device>;
}

#endif
