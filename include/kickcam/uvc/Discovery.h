#ifndef KICKCAM_UVC_DISCOVERY_H
#define KICKCAM_UVC_DISCOVERY_H

#include <string>
#include <vector>

#include "kickcam/DeviceInfo.h"
#include "kickcam/Error.h"

namespace kickcam::uvc
{
    // Each source is one capture node. A multifunction camera can have several sources on the same bus.
    struct Discovered
    {
        DeviceInfo info;    // USB manufacturer, product, serial number and bcdDevice
        std::string id;     // what Device::open takes: "/dev/video0"
        std::string bus;    // the physical device, shared by its sources: "usb-0000:c6:00.0-2"
        std::string source; // product name, plus " - " and the USB interface name when different
    };

    // Lists single-planar capture nodes in node order. Skips metadata nodes and nodes it cannot open. Opens nodes only
    // to query them.
    result<std::vector<Discovered>> discover();
}

#endif
