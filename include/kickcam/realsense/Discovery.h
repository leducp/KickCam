#ifndef KICKCAM_REALSENSE_DISCOVERY_H
#define KICKCAM_REALSENSE_DISCOVERY_H

#include <string>
#include <vector>

#include "kickcam/DeviceInfo.h"
#include "kickcam/Error.h"
#include "kickcam/uvc/Discovery.h"

namespace kickcam::realsense
{
    // A source of a supported RealSense device. A type of its own, not a uvc::Discovered: a caller that only knows uvc
    // must not open it as a plain UVC source without saying so.
    struct Discovered
    {
        DeviceInfo info;    // as uvc::Discovered
        std::string id;     // what Device::open takes: "/dev/video8"
        std::string bus;    // the physical device, shared by its sources
        std::string source; // "Depth", "Infrared" or "Color"
    };

    // The sources of the supported RealSense devices, the D455 for now, among those uvc::discover lists.
    result<std::vector<Discovered>> discover();
}

#endif
