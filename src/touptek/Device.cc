#include <cassert>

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

    namespace
    {
        class Waking final : public Opening<Device>
        {
        public:
            // The Altair 178C3 must have received the key over this USB connection.
            Waking(std::unique_ptr<usb::Usb> usb, VendorRequests const& requests, Model const& model, std::string vendor,
                   std::string product)
                : usb_{std::move(usb)}
                , requests_{requests}
                , model_{model}
                , vendor_{std::move(vendor)}
                , product_{std::move(product)}
                , ready_at_{steady_clock::now() + WAKE_PAUSE}
            {
            }

            result<std::unique_ptr<Device>> step() override
            {
                assert(usb_);
                if (steady_clock::now() < ready_at_)
                {
                    return make_unexpected(Errc::again);
                }
                auto done = awake(requests_);
                if (not done)
                {
                    return std::unexpected(done.error());
                }
                auto firmware = requests_.text(Text::firmware);
                if (not firmware)
                {
                    return std::unexpected(firmware.error());
                }
                auto hardware = requests_.text(Text::hardware);
                if (not hardware)
                {
                    return std::unexpected(hardware.error());
                }
                auto serial = read_serial(requests_);
                if (not serial)
                {
                    return std::unexpected(serial.error());
                }
                Identity const identity{std::move(vendor_), std::move(product_), std::move(*serial), std::move(*firmware),
                                        std::move(*hardware)};
                return std::make_unique<CameraDevice>(std::move(usb_), requests_, model_, identity);
            }

            steady_clock::time_point ready_at() const override
            {
                return ready_at_;
            }

        private:
            std::unique_ptr<usb::Usb> usb_;
            VendorRequests requests_;
            Model const& model_;
            std::string vendor_;
            std::string product_;
            steady_clock::time_point ready_at_;
        };
    }

    result<std::unique_ptr<Opening<Device>>> open_device(std::unique_ptr<usb::Usb> usb, Model const& model, std::string vendor,
                                                         std::string product)
    {
        VendorRequests requests{*usb, model};
        auto done = wake(requests);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        return std::make_unique<Waking>(std::move(usb), requests, model, std::move(vendor), std::move(product));
    }
}
