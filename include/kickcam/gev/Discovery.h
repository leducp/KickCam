#ifndef KICKCAM_GEV_DISCOVERY_H
#define KICKCAM_GEV_DISCOVERY_H

#include <chrono>
#include <expected>
#include <system_error>
#include <vector>

#include "kickcam/DeviceInfo.h"
#include "kickcam/gev/Address.h"

namespace kickcam::gev
{
    struct Discovered
    {
        DeviceInfo info;
        MacAddress mac;

        // Where the answer came from, and the host interface it arrived on.
        Endpoint control;

        Ipv4 netmask;
        Ipv4 gateway;
    };

    // Broadcasts on every IPv4 interface that is up and gathers the answers until the timeout. Devices answer by
    // broadcast, so a device whose address lies outside the interface's subnet is found too.
    std::expected<std::vector<Discovered>, std::error_code> discover(std::chrono::milliseconds timeout);

    // Fails with Errc::timeout when no device answers.
    std::expected<Discovered, std::error_code> discover(Endpoint device, std::chrono::milliseconds timeout);
}

#endif
