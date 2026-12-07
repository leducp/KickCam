#ifndef KICKCAM_GEV_NETWORK_H
#define KICKCAM_GEV_NETWORK_H

#include <cstdint>
#include <expected>
#include <string>
#include <system_error>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/gev/Address.h"

namespace kickcam::gev
{
    // The largest IP datagram the interface carries, so the largest stream packet size it allows.
    result<uint32_t> interface_mtu(uint32_t interface_index);

    // Changes the MTU for every connection on the interface. Needs CAP_NET_ADMIN on Linux (for example
    // setcap cap_net_admin+ep on the executable) and root on macOS; fails with operation_not_permitted otherwise.
    result<void> set_interface_mtu(uint32_t interface_index, uint32_t mtu);

    struct InterfaceAddress
    {
        Ipv4 address;
        Ipv4 netmask;
    };

    struct Interface
    {
        std::string name;
        uint32_t index;
        MacAddress mac; // zero without a link-layer address
        uint32_t mtu;
        std::vector<InterfaceAddress> addresses; // IPv4, aliases included
    };

    // The host's network interfaces.
    result<std::vector<Interface>> interfaces();
}

#endif
