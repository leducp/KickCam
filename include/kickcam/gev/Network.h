#ifndef KICKCAM_GEV_NETWORK_H
#define KICKCAM_GEV_NETWORK_H

#include <cstdint>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/gev/Address.h"

namespace kickcam::gev
{
    // Largest IP datagram and stream packet size the interface supports.
    result<uint32_t> interface_mtu(uint32_t interface_index);

    // Changes the MTU for all connections on the interface. Requires CAP_NET_ADMIN on Linux or root on macOS, otherwise
    // returns operation_not_permitted.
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
        bool broadcast; // up, running, broadcast capable with IPv4, not loopback
        bool up;
    };

    result<std::vector<Interface>> interfaces();

    // The interface that holds the address, up or not; Errc::not_available when none does.
    result<Interface> interface_of(Ipv4 address);
}

#endif
