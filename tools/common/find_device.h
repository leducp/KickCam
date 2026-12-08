#ifndef KICKCAM_TOOLS_COMMON_FIND_DEVICE_H
#define KICKCAM_TOOLS_COMMON_FIND_DEVICE_H

#include <expected>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

#include "kickcam/DeviceInfo.h"
#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Discovery.h"
#if defined(__linux__)
#include "kickcam/playerone/Discovery.h"
#include "kickcam/realsense/Discovery.h"
#include "kickcam/touptek/Discovery.h"
#include "kickcam/u3v/Discovery.h"
#include "kickcam/uvc/Discovery.h"
#endif

namespace kickcam::tools
{
#if defined(__linux__)
    using Found = std::variant<gev::Discovered, uvc::Discovered, playerone::Discovered, realsense::Discovered, u3v::Discovered,
                               touptek::Discovered>;

    // RealSense sources must select their own open overload.
    static_assert(not std::is_convertible_v<realsense::Discovered, uvc::Discovered>);
#else
    using Found = std::variant<gev::Discovered>;
#endif

    struct Cameras
    {
        std::vector<gev::Discovered> devices;
#if defined(__linux__)
        std::vector<uvc::Discovered> sources; // under the names of the backend that claims them
        std::vector<realsense::Discovered> claimed; // the sources the realsense backend opens
        std::vector<playerone::Discovered> cameras;
        std::vector<touptek::Discovered> touptek;
        std::vector<u3v::Discovered> usb3;
#endif
        std::string errors; // a line per transport whose discovery failed
    };

    Cameras discover_all(milliseconds timeout);

    // Vendor and model, the vendor left out when empty or equal to the model.
    std::string name_of(DeviceInfo const& info);

    // Try RealSense then UVC by video node or bus/source. Try Player One, Touptek and USB3 Vision by USB node, port or
    // serial (also GUID for USB3 Vision). Then try the path itself, such as a /dev/v4l link. Finally try GigE Vision by
    // IP, MAC, serial or user-defined name. Probe unlisted IP addresses directly.
    result<Found, std::string> find_camera(std::string const& wanted, milliseconds timeout);
}

#endif
