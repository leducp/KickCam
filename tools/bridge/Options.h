#ifndef KICKCAM_TOOLS_BRIDGE_OPTIONS_H
#define KICKCAM_TOOLS_BRIDGE_OPTIONS_H

#include <span>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/gev/Serving.h"

namespace kickcam::bridge
{
    struct Config
    {
        gev::ServingOptions options;
        std::vector<gev::ServedSource> sources; // a spec starting with / is a device path to detect
        bool stats{false};
        bool verbose{false};
    };

    // Checks the syntax; gev::Serving::open checks the rest.
    result<Config, std::string> parse(std::span<char* const> arguments);
}

#endif
