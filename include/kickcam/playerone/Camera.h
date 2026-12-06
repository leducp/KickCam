#ifndef KICKCAM_PLAYERONE_CAMERA_H
#define KICKCAM_PLAYERONE_CAMERA_H

#include "kickcam/camera.h"
#include "kickcam/playerone/Device.h"

namespace kickcam::playerone
{
    // open() takes what Device::open takes.
    using Camera = BasicCamera<Device>;
}

#endif
