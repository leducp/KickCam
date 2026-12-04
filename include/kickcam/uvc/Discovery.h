#ifndef KICKCAM_UVC_DISCOVERY_H
#define KICKCAM_UVC_DISCOVERY_H

#include <string>
#include <vector>

#include "kickcam/DeviceInfo.h"
#include "kickcam/Error.h"

namespace kickcam::uvc
{
    // A video source: a capture node of a camera. A camera with several functions, as a depth camera with infrared
    // and colour, has several sources on the same bus.
    struct Discovered
    {
        DeviceInfo info;    // USB manufacturer, product, serial number and bcdDevice
        std::string id;     // what Device::open takes: "/dev/video0"
        std::string bus;    // the physical device, shared by its sources: "usb-0000:c6:00.0-2"
        std::string source; // which source of it: the product name, then " - " and its USB interface's name when that
                            // differs, as "Intel(R) RealSense(TM) Depth Camera 455 - Depth"
    };

    // Lists the V4L2 single-planar capture nodes, in node order; metadata nodes are skipped. Opens each node only to
    // query it, and skips a node it cannot open.
    result<std::vector<Discovered>> discover();
}

#endif
