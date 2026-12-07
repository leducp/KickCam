#ifndef KICKCAM_REALSENSE_CAMERA_H
#define KICKCAM_REALSENSE_CAMERA_H

#include "kickcam/camera.h"
#include "kickcam/realsense/Device.h"

namespace kickcam::realsense
{
    // open() takes what Device::open takes.
    using Camera = BasicCamera<Device>;
}

#endif
