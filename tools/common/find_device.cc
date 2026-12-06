#include "kickcam/Error.h"
#include "find_device.h"

#include <arpa/inet.h>

#include <format>

namespace kickcam::tools
{
    result<gev::Discovered, std::string> find_device(std::vector<gev::Discovered> const& devices, std::string const& wanted,
                                                            milliseconds timeout)
    {
        for (auto const& device : devices)
        {
            if (wanted == to_string(device.control.address) or wanted == to_string(device.mac) or wanted == device.info.serial
                or wanted == device.info.user_name)
            {
                return device;
            }
        }

        // A device behind a router does not hear the broadcast: ask its address directly.
        gev::Endpoint endpoint;
        if (::inet_pton(AF_INET, wanted.c_str(), endpoint.address.bytes.data()) != 1)
        {
            return std::unexpected(std::format("no device matches {}", wanted));
        }
        auto device = gev::discover(endpoint, timeout);
        if (not device)
        {
            return std::unexpected(std::format("{}: {}", wanted, device.error().message()));
        }
        return *device;
    }

#if defined(__linux__)
    result<uvc::Discovered, std::string> find_source(std::vector<uvc::Discovered> const& sources, std::string const& wanted)
    {
        for (auto const& source : sources)
        {
            if (wanted == source.id or wanted == source.bus + "/" + source.source)
            {
                return source;
            }
        }
        return std::unexpected(std::format("no source matches {}", wanted));
    }
#endif

    result<Found, std::string> find_camera(std::string const& wanted, milliseconds timeout)
    {
#if defined(__linux__)
        auto sources = uvc::discover();
        if (sources)
        {
            auto source = find_source(*sources, wanted);
            if (source)
            {
                return *source;
            }
        }
        auto cameras = playerone::discover();
        if (cameras)
        {
            for (auto const& camera : *cameras)
            {
                if (wanted == camera.id or wanted == camera.bus or (not camera.info.serial.empty() and wanted == camera.info.serial))
                {
                    return camera;
                }
            }
        }
        if (wanted.starts_with('/'))
        {
            return uvc::Discovered{{}, wanted, {}, wanted};
        }
#endif
        std::vector<gev::Discovered> devices;
        auto discovered = gev::discover(timeout);
        if (discovered)
        {
            devices = std::move(*discovered);
        }
        return find_device(devices, wanted, timeout);
    }
}
