#include <array>
#include <cassert>
#include <format>
#include <tuple>

#include "playerone/CameraDevice.h"
#include "playerone/Program.h"

namespace kickcam::playerone
{
    namespace
    {
        constexpr uint8_t VERSION = 0x2B;
    }

    CameraDevice::CameraDevice(std::unique_ptr<usb::Usb> usb, Model const& model, Identity const& identity)
        : usb_{std::move(usb)}
        , requests_{*usb_}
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

    CameraDevice::~CameraDevice()
    {
        std::ignore = rest(requests_);
    }

    usb::Usb& CameraDevice::usb()
    {
        return *usb_;
    }

    Requests& CameraDevice::requests()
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

    result<std::string> read_serial(Requests& requests)
    {
        std::array<uint8_t, 20> serial{};
        auto done = requests.read(SERIAL_NUMBER, serial);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        std::string text{serial.begin(), serial.end()};
        text.erase(text.find_last_not_of(std::string_view{"\0 ", 2}) + 1);
        return text;
    }

    namespace
    {
        class Waking final : public Opening<Device>
        {
        public:
            Waking(std::unique_ptr<usb::Usb> usb, Model const& model, Identity identity)
                : usb_{std::move(usb)}
                , model_{model}
                , identity_{std::move(identity)}
                , ready_at_{steady_clock::now() + POWER_UP_PAUSE}
            {
            }

            result<std::unique_ptr<Device>> step() override
            {
                assert(usb_);
                if (steady_clock::now() < ready_at_)
                {
                    return make_unexpected(Errc::again);
                }
                Requests requests{*usb_};
                auto done = wake(requests);
                if (not done)
                {
                    return std::unexpected(done.error());
                }
                auto device = std::make_unique<CameraDevice>(std::move(usb_), model_, identity_);
                done = apply(device->requests(), model_, device->registers().settings());
                std::array<uint8_t, 8> temperatures{};
                if (done)
                {
                    done = device->requests().read(TEMPERATURES, temperatures);
                }
                if (done)
                {
                    done = rest(device->requests());
                }
                if (not done)
                {
                    return std::unexpected(done.error());
                }
                return device;
            }

            steady_clock::time_point ready_at() const override
            {
                return ready_at_;
            }

        private:
            std::unique_ptr<usb::Usb> usb_;
            Model const& model_;
            Identity identity_;
            steady_clock::time_point ready_at_;
        };
    }

    result<std::unique_ptr<Opening<Device>>> open_device(std::unique_ptr<usb::Usb> usb, Model const& model, std::string vendor,
                                                         std::string product)
    {
        Requests requests{*usb};
        auto serial = read_serial(requests);
        if (not serial)
        {
            return std::unexpected(serial.error());
        }
        std::array<uint8_t, 1> bridge{};
        std::array<uint8_t, 5> version{};
        auto done = requests.read(BRIDGE_VERSION, bridge);
        if (done)
        {
            done = requests.controller_read(VERSION, version);
        }
        if (done)
        {
            done = power_up(requests, model);
        }
        if (not done)
        {
            return std::unexpected(done.error());
        }

        Identity identity{std::move(vendor), std::move(product), std::move(*serial),
                          std::format("{:02x}/{:02x}.{:02x}.{:02x}.{:02x}.{:02x}", bridge[0], version[0], version[1], version[2], version[3], version[4])};
        return std::make_unique<Waking>(std::move(usb), model, std::move(identity));
    }
}
