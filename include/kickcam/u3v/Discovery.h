#ifndef KICKCAM_U3V_DISCOVERY_H
#define KICKCAM_U3V_DISCOVERY_H

#include <string>
#include <vector>

#include "kickcam/DeviceInfo.h"
#include "kickcam/Error.h"

namespace kickcam::u3v
{
    // Identity strings come from the Device Info descriptor, read without claiming the camera; they are empty when the
    // OS refuses the node.
    struct Discovered
    {
        DeviceInfo info;
        std::string id;   // what Device::open takes: "/dev/bus/usb/002/005"
        std::string bus;  // the USB port, stable across replugs: "2-1"
        std::string guid; // stable across ports: vendor id then a serial, "2676XXXXXXXX"
        int speed{0};     // Mb/s, 5000 for SuperSpeed
    };

    // Lists the USB devices with a USB3 Vision function in their active configuration, in port order.
    result<std::vector<Discovered>> discover();
}

#endif
