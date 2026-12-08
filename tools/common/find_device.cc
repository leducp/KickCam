#include "kickcam/Error.h"
#include "find_device.h"

#include <arpa/inet.h>

#include <algorithm>
#include <filesystem>
#include <format>
#include <string_view>

namespace kickcam::tools
{
    namespace
    {
        template<typename T>
        std::vector<T> take(result<std::vector<T>> found, std::string_view transport, std::string& errors)
        {
            if (found)
            {
                return std::move(*found);
            }
            if (not errors.empty())
            {
                errors += '\n';
            }
            errors += std::format("{} discovery: {}", transport, found.error().message());
            return {};
        }
    }

    Cameras discover_all(milliseconds timeout)
    {
        Cameras all;
        all.devices = take(gev::discover(timeout), "GigE Vision", all.errors);
#if defined(__linux__)
        all.sources = take(uvc::discover(), "UVC", all.errors);
        all.claimed = take(realsense::discover(), "RealSense", all.errors);
        for (uvc::Discovered& source : all.sources)
        {
            auto const found = std::ranges::find(all.claimed, source.id, &realsense::Discovered::id);
            if (found != all.claimed.end())
            {
                source.source = found->source;
            }
        }
        all.cameras = take(playerone::discover(), "Player One", all.errors);
        all.touptek = take(touptek::discover(), "Touptek", all.errors);
        all.usb3 = take(u3v::discover(), "USB3 Vision", all.errors);
#endif
        return all;
    }

    result<Found, std::string> find_camera(std::string const& wanted, milliseconds timeout)
    {
        std::string errors;
#if defined(__linux__)
        std::error_code ignored;
        std::string const node = std::filesystem::canonical(wanted, ignored).string();
        for (auto const& source : take(realsense::discover(), "RealSense", errors))
        {
            if (node == source.id or wanted == source.bus + "/" + source.source)
            {
                return source;
            }
        }
        for (auto const& source : take(uvc::discover(), "UVC", errors))
        {
            if (wanted == source.id or wanted == source.bus + "/" + source.source)
            {
                return source;
            }
        }
        for (auto const& camera : take(playerone::discover(), "Player One", errors))
        {
            if (wanted == camera.id or wanted == camera.bus or (not camera.info.serial.empty() and wanted == camera.info.serial))
            {
                return camera;
            }
        }
        for (auto const& camera : take(touptek::discover(), "Touptek", errors))
        {
            if (wanted == camera.id or wanted == camera.bus or (not camera.info.serial.empty() and wanted == camera.info.serial))
            {
                return camera;
            }
        }
        for (auto const& camera : take(u3v::discover(), "USB3 Vision", errors))
        {
            if (wanted == camera.id or wanted == camera.bus or (not camera.guid.empty() and wanted == camera.guid)
                or (not camera.info.serial.empty() and wanted == camera.info.serial))
            {
                return camera;
            }
        }
        if (wanted.starts_with('/'))
        {
            return uvc::Discovered{{}, wanted, {}, wanted};
        }
#endif
        for (auto const& device : take(gev::discover(timeout), "GigE Vision", errors))
        {
            if (wanted == to_string(device.control.address) or wanted == to_string(device.mac) or wanted == device.info.serial
                or wanted == device.info.user_name)
            {
                return device;
            }
        }

        // Discovery broadcasts cannot reach a device behind a router.
        gev::Endpoint endpoint;
        if (::inet_pton(AF_INET, wanted.c_str(), endpoint.address.bytes.data()) != 1)
        {
            std::string message = std::format("no device matches {}", wanted);
            if (not errors.empty())
            {
                message += '\n' + errors;
            }
            return std::unexpected(message);
        }
        auto device = gev::discover(endpoint, timeout);
        if (not device)
        {
            return std::unexpected(std::format("{}: {}", wanted, device.error().message()));
        }
        return *device;
    }

    std::string name_of(DeviceInfo const& info)
    {
        if (info.vendor.empty() or info.vendor == info.model)
        {
            return info.model;
        }
        return info.vendor + " " + info.model;
    }
}
