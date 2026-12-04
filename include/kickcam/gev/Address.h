#ifndef KICKCAM_GEV_ADDRESS_H
#define KICKCAM_GEV_ADDRESS_H

#include <array>
#include <cstdint>
#include <string>

namespace kickcam::gev
{
    constexpr uint16_t GVCP_PORT = 3956;

    struct Ipv4
    {
        std::array<uint8_t, 4> bytes{};

        bool operator==(Ipv4 const&) const = default;
    };

    struct MacAddress
    {
        std::array<uint8_t, 6> bytes{};

        bool operator==(MacAddress const&) const = default;
    };

    struct Endpoint
    {
        Ipv4 address;
        uint16_t port{GVCP_PORT};

        // 0 lets the routing table choose. A device outside every local subnet is reached only through its interface.
        uint32_t interface_index{0};

        bool operator==(Endpoint const&) const = default;
    };

    std::string to_string(Ipv4 address);
    std::string to_string(MacAddress address);
}

#endif
