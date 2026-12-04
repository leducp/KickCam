#ifndef KICKCAM_TOOLS_COMMON_FIND_DEVICE_H
#define KICKCAM_TOOLS_COMMON_FIND_DEVICE_H

#include <expected>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Discovery.h"

namespace kickcam::tools
{
    // Matches the IP address, the MAC address, the serial number or the user-defined name. An IP address missing from
    // the discovered devices is asked directly.
    result<gev::Discovered, std::string> find_device(std::vector<gev::Discovered> const& devices, std::string const& wanted,
                                                            milliseconds timeout);
}

#endif
