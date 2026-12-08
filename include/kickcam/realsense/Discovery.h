#ifndef KICKCAM_REALSENSE_DISCOVERY_H
#define KICKCAM_REALSENSE_DISCOVERY_H

#include <string>
#include <vector>

#include "kickcam/DeviceInfo.h"
#include "kickcam/Error.h"
#include "kickcam/uvc/Discovery.h"

namespace kickcam::realsense
{
    // Open RealSense sources with the RealSense backend to access their device-specific features.
    struct Discovered
    {
        DeviceInfo info;    // as uvc::Discovered
        std::string id;     // what Device::open takes: "/dev/video8"
        std::string bus;    // the physical device, shared by its sources
        std::string source; // "Depth", "Infrared" or "Color"
    };

    // Lists D455 sources found by uvc::discover.
    result<std::vector<Discovered>> discover();
}

#endif
