#include <array>
#include <filesystem>

#include "Listing.h"
#include "SysfsAttribute.h"
#include "touptek/CameraDevice.h"
#include "touptek/Program.h"
#include "usb/Usbfs.h"

namespace kickcam::touptek
{
    namespace
    {
        namespace fs = std::filesystem;

        constexpr uint8_t CONFIGURATION = 1;
        constexpr std::array<uint8_t, 1> INTERFACES{0};

        Model const* model_at(fs::path const& usb)
        {
            int const vendor = hex_attribute(usb / "idVendor");
            int const product = hex_attribute(usb / "idProduct");
            if (vendor < 0 or product < 0)
            {
                return nullptr;
            }
            return model_of(static_cast<uint16_t>(vendor), static_cast<uint16_t>(product));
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
            Model const* model = model_at(port.sysfs);
            if (model == nullptr)
            {
                continue;
            }
            DeviceInfo const info{attribute(port.sysfs / "manufacturer"), attribute(port.sysfs / "product"), "", "", ""};
            Discovered camera{"touptek:" + port.node, info, port.name};
            // Altair 178C3: the EEPROM answers without the key or the controller reset.
            auto opened = usb::open_usbfs(port.node, CONFIGURATION, INTERFACES, false);
            if (opened)
            {
                VendorRequests requests{**opened, *model};
                camera.info.serial = read_serial(requests).value_or("");
            }
            cameras.push_back(std::move(camera));
        }
        return cameras;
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
        // Altair 178C3 discovery uses vendor requests without SET_CONFIGURATION.
        auto opened = usb::open_usbfs(path, CONFIGURATION, INTERFACES, false);
        if (not opened)
        {
            return std::unexpected(opened.error());
        }
        return open_device(std::move(*opened), *model, attribute(*usb / "manufacturer"), attribute(*usb / "product"));
    }
}
