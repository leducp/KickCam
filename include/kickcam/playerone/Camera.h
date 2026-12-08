#ifndef KICKCAM_PLAYERONE_CAMERA_H
#define KICKCAM_PLAYERONE_CAMERA_H

#include "kickcam/camera.h"
#include "kickcam/playerone/Device.h"

namespace kickcam::playerone
{
    // parse() the device a finished Device::open() opening yields.
    using Camera = BasicCamera<Device>;
}

#endif
