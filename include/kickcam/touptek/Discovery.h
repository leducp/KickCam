#ifndef KICKCAM_TOUPTEK_DISCOVERY_H
#define KICKCAM_TOUPTEK_DISCOVERY_H

#include <string>
#include <vector>

#include "kickcam/DeviceInfo.h"
#include "kickcam/Error.h"

namespace kickcam::touptek
{
    struct Discovered
    {
        DeviceInfo info; // USB manufacturer and product; the serial number only when no other process holds the camera
        std::string id;  // what Device::open takes: "/dev/bus/usb/004/003"
        std::string bus; // the USB port, stable across replugs: "4-1"
    };

    // Lists the Touptek cameras KickCam knows, in port order.
    result<std::vector<Discovered>> discover();
}

#endif
