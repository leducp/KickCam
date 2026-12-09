#ifndef KICKCAM_GEV_ADDRESS_H
#define KICKCAM_GEV_ADDRESS_H

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include "kickcam/Error.h"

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

        // Interface 0 uses the routing table. Specify the interface to reach a device outside all local subnets.
        uint32_t interface_index{0};

        bool operator==(Endpoint const&) const = default;
    };

    std::string to_string(Ipv4 address);
    std::string to_string(MacAddress address);

    // "<IPv4>" or "<IPv4>%<interface>". Errc::invalid_parameter when the text does not start with an IPv4 address,
    // Errc::device_lost when the interface is missing.
    result<Endpoint> to_endpoint(std::string_view text);
}

#endif
