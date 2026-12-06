#ifndef KICKCAM_TOOLS_COMMON_FIND_DEVICE_H
#define KICKCAM_TOOLS_COMMON_FIND_DEVICE_H

#include <expected>
#include <string>
#include <variant>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Discovery.h"
#if defined(__linux__)
#include "kickcam/playerone/Discovery.h"
#include "kickcam/uvc/Discovery.h"
#endif

namespace kickcam::tools
{
#if defined(__linux__)
    using Found = std::variant<gev::Discovered, uvc::Discovered, playerone::Discovered>;
#else
    using Found = std::variant<gev::Discovered>;
#endif

    // Matches the IP address, the MAC address, the serial number or the user-defined name. An IP address missing from
    // the discovered devices is asked directly.
    result<gev::Discovered, std::string> find_device(std::vector<gev::Discovered> const& devices, std::string const& wanted,
                                                            milliseconds timeout);

#if defined(__linux__)
    // Matches the video node, or bus/source as "usb-0000:c6:00.0-2/Depth".
    result<uvc::Discovered, std::string> find_source(std::vector<uvc::Discovered> const& sources, std::string const& wanted);
#endif

    // The UVC source find_source matches, else the Player One camera at that USB node, port or serial number, else a
    // path as it is, as a /dev/v4l link, else the GigE Vision device find_device matches.
    result<Found, std::string> find_camera(std::string const& wanted, milliseconds timeout);
}

#endif
