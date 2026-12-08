#ifndef KICKCAM_TOOLS_COMMON_FIND_DEVICE_H
#define KICKCAM_TOOLS_COMMON_FIND_DEVICE_H

#include <expected>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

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

    // A visitor overloaded on uvc::Discovered would otherwise open a RealSense source as a plain UVC one.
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

    // The cameras of every transport built in.
    Cameras discover_all(milliseconds timeout);

    // The RealSense source at that video node or bus/source, else the UVC source at that video node or bus/source, as
    // "usb-0000:c6:00.0-2/Depth", else the Player One or Touptek camera at that USB node, port or serial number, else the USB3
    // Vision camera at that USB node, port, GUID or serial number, else a path as it is, as a /dev/v4l link, else the GigE Vision device at that IP address, MAC address, serial number or
    // user-defined name. An IP address missing from the discovered devices is asked directly.
    result<Found, std::string> find_camera(std::string const& wanted, milliseconds timeout);
}

#endif
