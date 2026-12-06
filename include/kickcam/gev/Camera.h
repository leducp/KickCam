#ifndef KICKCAM_GEV_CAMERA_H
#define KICKCAM_GEV_CAMERA_H

#include "kickcam/camera.h"
#include "kickcam/gev/Device.h"

namespace kickcam::gev
{
    // open() takes what Device::open takes, and tells the device the XML's schema version.
    using Camera = BasicCamera<Device>;
}

#endif
