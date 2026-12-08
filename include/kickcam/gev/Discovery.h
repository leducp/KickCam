#ifndef KICKCAM_GEV_DISCOVERY_H
#define KICKCAM_GEV_DISCOVERY_H

#include <expected>
#include <system_error>
#include <vector>

#include "kickcam/DeviceInfo.h"
#include "kickcam/Error.h"
#include "kickcam/duration.h"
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

    // Broadcasts on every active, running, broadcast-capable non-loopback IPv4 interface. Collects replies until
    // timeout, including broadcast replies from outside the subnet.
    result<std::vector<Discovered>> discover(milliseconds timeout);

    // Fails with Errc::timeout when no device answers.
    result<Discovered> discover(Endpoint device, milliseconds timeout);
}

#endif
