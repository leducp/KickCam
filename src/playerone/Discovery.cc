#include <algorithm>
#include <array>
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
        constexpr std::array<uint8_t, 1> INTERFACES{0};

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
            int const bus = decimal_attribute(usb / "busnum");
            int const address = decimal_attribute(usb / "devnum");
            if (bus < 0 or address < 0)
            {
                continue;
            }
            Discovered camera{DeviceInfo{attribute(usb / "manufacturer"), attribute(usb / "product"), "", "", ""},
                              std::format("/dev/bus/usb/{:03}/{:03}", bus, address), name};
            auto opened = usb::open_usbfs(camera.id, CONFIGURATION, INTERFACES, false);
            if (opened)
            {
                VendorRequests requests{**opened};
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

    result<Discovered> find(std::string_view wanted)
    {
        auto cameras = discover();
        if (not cameras)
        {
            return std::unexpected(cameras.error());
        }
        for (Discovered& camera : *cameras)
        {
            if (wanted == camera.id or wanted == camera.bus or (not camera.info.serial.empty() and wanted == camera.info.serial))
            {
                return std::move(camera);
            }
        }
        return make_unexpected(Errc::device_lost);
    }

    result<std::unique_ptr<Opening<Device>>> Device::open(std::string_view id)
    {
        std::string const path{id};
        auto usb = char_device(path);
        if (not usb)
        {
            return std::unexpected(usb.error());
        }
        Model const* model = model_at(*usb);
        if (model == nullptr)
        {
            return make_unexpected(Errc::not_available);
        }
        auto opened = usb::open_usbfs(path, CONFIGURATION, INTERFACES, true);
        if (not opened)
        {
            return std::unexpected(opened.error());
        }
        return open_device(std::move(*opened), *model, attribute(*usb / "manufacturer"), attribute(*usb / "product"));
    }
}
