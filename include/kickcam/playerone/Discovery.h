#ifndef KICKCAM_PLAYERONE_DISCOVERY_H
#define KICKCAM_PLAYERONE_DISCOVERY_H

#include <string>
#include <string_view>
#include <vector>

#include "kickcam/DeviceInfo.h"
#include "kickcam/Error.h"

namespace kickcam::playerone
{
    struct Discovered
    {
        DeviceInfo info; // USB manufacturer and product; the serial number only when no other process holds the camera
        std::string id;  // USB device node for open(), e.g. /dev/bus/usb/004/003
        std::string bus; // the USB port, stable across replugs: "4-1"
    };

    // Lists the Player One cameras KickCam knows, in port order.
    result<std::vector<Discovered>> discover();

    // The camera whose node, port or serial is wanted; Errc::device_lost when none matches.
    result<Discovered> find(std::string_view wanted);
}

#endif
