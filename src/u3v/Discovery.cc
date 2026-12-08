#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <vector>

#include "Listing.h"
#include "SysfsAttribute.h"
#include "kickcam/u3v/Device.h"
#include "kickcam/u3v/Stream.h"
#include "u3v/Descriptors.h"
#include "u3v/UsbDevice.h"
#include "usb/Usbfs.h"

namespace kickcam::u3v
{
    namespace
    {
        namespace fs = std::filesystem;

        result<Function> describe(fs::path const& usb)
        {
            int const configuration = decimal_attribute(usb / "bConfigurationValue");
            if (configuration < 0)
            {
                return make_unexpected(Errc::not_available);
            }
            std::ifstream file{usb / "descriptors", std::ios::binary};
            std::vector<uint8_t> const descriptors{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
            return parse_descriptors(descriptors, static_cast<uint8_t>(configuration));
        }
    }

    result<std::vector<Discovered>> discover()
    {
        auto ports = usb::ports();
        if (not ports)
        {
            return std::unexpected(ports.error());
        }
        std::vector<Discovered> cameras;
        for (usb::Port const& port : *ports)
        {
            auto function = describe(port.sysfs);
            if (not function)
            {
                continue;
            }
            Discovered camera;
            auto opened = usb::open_usbfs(port.node, 0, {}, false);
            if (opened)
            {
                camera = identify(**opened, function->strings).value_or(Discovered{});
            }
            camera.spec = "u3v:" + port.node;
            camera.location = port.name;
            camera.detail = std::format("{} Mb/s", decimal_attribute(port.sysfs / "speed"));
            if (not camera.aliases.empty())
            {
                camera.detail = std::format("GUID {}, {}", camera.aliases.front(), camera.detail);
            }
            cameras.push_back(std::move(camera));
        }
        return cameras;
    }

    result<std::unique_ptr<Device>> Device::open(std::string_view id)
    {
        std::string const path{id};
        auto usb = char_device(path);
        if (not usb)
        {
            return std::unexpected(usb.error());
        }
        auto function = describe(*usb);
        if (not function)
        {
            return std::unexpected(function.error());
        }
        std::vector<uint8_t> interfaces{function->control};
        if (function->event)
        {
            interfaces.push_back(function->event->interface);
        }
        if (function->stream)
        {
            interfaces.push_back(function->stream->interface);
        }
        auto opened = usb::open_usbfs(path, 0, interfaces, false);
        if (not opened)
        {
            return std::unexpected(opened.error());
        }
        return open_device(std::move(*opened), *function);
    }

    result<std::unique_ptr<Stream>> Stream::open(Device& device, StreamOptions options)
    {
        return open_stream(device, options, usb::usbfs_limit());
    }
}
