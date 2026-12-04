#include <format>

#include "kickcam/gev/Address.h"

namespace kickcam::gev
{
    std::string to_string(Ipv4 address)
    {
        auto const& b = address.bytes;
        return std::format("{}.{}.{}.{}", b[0], b[1], b[2], b[3]);
    }

    std::string to_string(MacAddress address)
    {
        auto const& b = address.bytes;
        return std::format("{:02x}:{:02x}:{:02x}:{:02x}:{:02x}:{:02x}", b[0], b[1], b[2], b[3], b[4], b[5]);
    }
}
