#include <sys/stat.h>
#include <sys/sysmacros.h>

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <format>

#include "SysfsAttribute.h"
#include "kickcam/playerone/Discovery.h"
#include "playerone/CameraDevice.h"
#include "usb/Usbfs.h"

namespace kickcam::playerone
{
    namespace
    {
        namespace fs = std::filesystem;

        constexpr int VENDOR_ID = 0xa0a0;
        constexpr uint8_t CONFIGURATION = 1;
        constexpr uint8_t INTERFACE = 0;

        // nullptr unless the USB device directory is a Player One camera KickCam knows.
        Model const* model_at(fs::path const& usb)
        {
            if (hex_attribute(usb / "idVendor") != VENDOR_ID)
            {
                return nullptr;
            }
            int const product = hex_attribute(usb / "idProduct");
            if (product < 0)
            {
                return nullptr;
            }
            return model_of(static_cast<uint16_t>(product));
        }

        int decimal_attribute(fs::path const& path)
        {
            std::string const text = attribute(path);
            int value = -1;
            std::from_chars(text.data(), text.data() + text.size(), value);
            return value;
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
            if (name.find(':') != std::string::npos or model_at(usb) == nullptr)
            {
                continue;
            }
            Discovered camera{DeviceInfo{attribute(usb / "manufacturer"), attribute(usb / "product"), "", "", ""},
                              std::format("/dev/bus/usb/{:03}/{:03}", decimal_attribute(usb / "busnum"), decimal_attribute(usb / "devnum")),
                              name};
            auto opened = usb::open_usbfs(camera.id, CONFIGURATION, INTERFACE, false);
            if (opened)
            {
                Requests requests{**opened};
                camera.info.serial = read_serial(requests).value_or("");
            }
            cameras.push_back(std::move(camera));
        }
        if (error)
        {
            return std::unexpected(error);
        }
        std::ranges::sort(cameras, {}, &Discovered::bus);
        return cameras;
    }

    result<std::unique_ptr<Device>> Device::open(std::string_view id)
    {
        std::string const path{id};
        struct stat status{};
        if (::stat(path.c_str(), &status) < 0)
        {
            if (errno == ENOENT)
            {
                return make_unexpected(Errc::device_lost);
            }
            return last_error();
        }
        if (not S_ISCHR(status.st_mode))
        {
            return make_unexpected(Errc::not_available);
        }
        fs::path const usb = std::format("/sys/dev/char/{}:{}", major(status.st_rdev), minor(status.st_rdev));
        Model const* model = model_at(usb);
        if (model == nullptr)
        {
            return make_unexpected(Errc::not_available);
        }
        auto opened = usb::open_usbfs(path, CONFIGURATION, INTERFACE, true);
        if (not opened)
        {
            return std::unexpected(opened.error());
        }
        return open_device(std::move(*opened), *model, attribute(usb / "manufacturer"), attribute(usb / "product"));
    }
}
