#ifndef KICKCAM_U3V_DISCOVERY_H
#define KICKCAM_U3V_DISCOVERY_H

#include <string>
#include <string_view>
#include <vector>

#include "kickcam/DeviceInfo.h"
#include "kickcam/Error.h"

namespace kickcam::u3v
{
    // Reads Device Info strings without claiming the camera. They are empty if the OS denies access.
    struct Discovered
    {
        DeviceInfo info;
        std::string id;   // what Device::open takes: "/dev/bus/usb/002/005"
        std::string bus;  // the USB port, stable across replugs: "2-1"
        std::string guid; // stable across ports: vendor id then a serial, "2676XXXXXXXX"
        int speed{0};     // Mb/s, 5000 for SuperSpeed
    };

    // Lists devices whose active configuration includes USB3 Vision, in port order.
    result<std::vector<Discovered>> discover();

    // The camera whose node, port, GUID or serial is wanted; Errc::device_lost when none matches.
    result<Discovered> find(std::string_view wanted);
}

#endif
