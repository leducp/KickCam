#include <arpa/inet.h>
#include <net/if.h>

#include <charconv>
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

    result<Endpoint> to_endpoint(std::string_view text)
    {
        Endpoint endpoint;
        std::size_t const percent = text.find('%');
        std::string_view const host = text.substr(0, percent);
        std::size_t const colon = host.find(':');
        std::string const address{host.substr(0, colon)};
        if (::inet_pton(AF_INET, address.c_str(), endpoint.address.bytes.data()) != 1)
        {
            return make_unexpected(Errc::invalid_parameter, std::format("{} is not an IPv4 address", address));
        }
        if (colon != std::string_view::npos)
        {
            std::string_view const port = host.substr(colon + 1);
            char const* end = port.data() + port.size();
            uint32_t value = 0;
            auto const parsed = std::from_chars(port.data(), end, value);
            if (parsed.ec != std::errc{} or parsed.ptr != end or value == 0 or value > UINT16_MAX)
            {
                return make_unexpected(Errc::invalid_parameter, std::format("{}: the port is not 1 to 65535", text));
            }
            endpoint.port = static_cast<uint16_t>(value);
        }
        if (percent != std::string_view::npos)
        {
            std::string const interface{text.substr(percent + 1)};
            endpoint.interface_index = ::if_nametoindex(interface.c_str());
            if (endpoint.interface_index == 0)
            {
                return make_unexpected(Errc::device_lost, std::format("no interface {}", interface));
            }
        }
        return endpoint;
    }
}
