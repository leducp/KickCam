#include "touptek/CameraDevice.h"
#include "touptek/Program.h"

namespace kickcam::touptek
{
    CameraDevice::CameraDevice(std::unique_ptr<usb::Usb> usb, VendorRequests const& requests, Model const& model, Identity const& identity)
        : usb_{std::move(usb)}
        , requests_{requests}
        , model_{model}
        , registers_{model, requests_, identity}
    {
    }

    void CameraDevice::keep(std::vector<uint8_t> storage)
    {
        kept_.push_back(std::move(storage));
    }

    bool CameraDevice::stranded() const
    {
        return not kept_.empty();
    }

    usb::Usb& CameraDevice::usb()
    {
        return *usb_;
    }

    VendorRequests& CameraDevice::requests()
    {
        return requests_;
    }

    Model const& CameraDevice::model() const
    {
        return model_;
    }

    Registers& CameraDevice::registers()
    {
        return registers_;
    }

    result<void> CameraDevice::read(uint64_t address, std::span<uint8_t> data)
    {
        return registers_.read(address, data);
    }

    result<void> CameraDevice::write(uint64_t address, std::span<uint8_t const> data)
    {
        return registers_.write(address, data);
    }

    result<std::string> CameraDevice::xml()
    {
        return registers_.xml();
    }

    result<std::unique_ptr<Device>> open_device(std::unique_ptr<usb::Usb> usb, Model const& model, std::string vendor,
                                                std::string product)
    {
        VendorRequests requests{*usb, model};
        auto done = wake(requests);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        auto firmware = requests.text(Text::firmware);
        if (not firmware)
        {
            return std::unexpected(firmware.error());
        }
        auto hardware = requests.text(Text::hardware);
        if (not hardware)
        {
            return std::unexpected(hardware.error());
        }
        auto serial = read_serial(requests);
        if (not serial)
        {
            return std::unexpected(serial.error());
        }
        Identity const identity{std::move(vendor), std::move(product), std::move(*serial), std::move(*firmware), std::move(*hardware)};
        return std::make_unique<CameraDevice>(std::move(usb), requests, model, identity);
    }
}
