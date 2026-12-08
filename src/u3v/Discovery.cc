#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <vector>

#include "SysfsAttribute.h"
#include "kickcam/u3v/Discovery.h"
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
        std::vector<Discovered> cameras;
        std::error_code error;
        fs::directory_iterator it{"/sys/bus/usb/devices", error};
        if (error == std::errc::no_such_file_or_directory)
        {
            return cameras;
        }
        for (; not error and it != fs::directory_iterator{}; it.increment(error))
        {
            fs::path const usb = it->path();
            std::string const name = usb.filename().string();
            if (name.find(':') != std::string::npos)
            {
                continue;
            }
            auto function = describe(usb);
            int const bus = decimal_attribute(usb / "busnum");
            int const address = decimal_attribute(usb / "devnum");
            if (not function or bus < 0 or address < 0)
            {
                continue;
            }
            std::string const id = std::format("/dev/bus/usb/{:03}/{:03}", bus, address);
            Discovered camera;
            auto opened = usb::open_usbfs(id, 0, {}, false);
            if (opened)
            {
                camera = identify(**opened, function->strings).value_or(Discovered{});
            }
            camera.id = id;
            camera.bus = name;
            camera.speed = decimal_attribute(usb / "speed");
            cameras.push_back(std::move(camera));
        }
        if (error)
        {
            return std::unexpected(error);
        }
        std::ranges::sort(cameras, {}, &Discovered::bus);
        return cameras;
    }

    result<Discovered> find(std::string_view wanted)
    {
        auto cameras = discover();
        if (not cameras)
        {
            return std::unexpected(cameras.error());
        }
        for (Discovered& camera : *cameras)
        {
            if (wanted == camera.id or wanted == camera.bus or (not camera.guid.empty() and wanted == camera.guid)
                or (not camera.info.serial.empty() and wanted == camera.info.serial))
            {
                return std::move(camera);
            }
        }
        return make_unexpected(Errc::device_lost);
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
