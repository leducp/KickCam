#ifndef KICKCAM_U3V_CAMERA_H
#define KICKCAM_U3V_CAMERA_H

#include "kickcam/camera.h"
#include "kickcam/u3v/Device.h"

namespace kickcam::u3v
{
    // open() takes what Device::open takes.
    using Camera = BasicCamera<Device>;
}

#endif
