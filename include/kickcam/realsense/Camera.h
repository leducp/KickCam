#ifndef KICKCAM_REALSENSE_CAMERA_H
#define KICKCAM_REALSENSE_CAMERA_H

#include "kickcam/camera.h"
#include "kickcam/realsense/Device.h"

namespace kickcam::realsense
{
    // parse() the device a finished Device::open() opening yields.
    using Camera = BasicCamera<Device>;
}

#endif
