#ifndef KICKCAM_GEV_CAMERA_H
#define KICKCAM_GEV_CAMERA_H

#include "kickcam/camera.h"
#include "kickcam/gev/Device.h"

namespace kickcam::gev
{
    // Accepts Device::open arguments and sets the device's XML schema version.
    using Camera = BasicCamera<Device>;
}

#endif
