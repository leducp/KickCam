#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <utility>

#include "kickcam/bytes.h"
#include "touptek/VendorRequests.h"

namespace kickcam::touptek
{
    namespace
    {
        constexpr uint8_t OUT = 0x40;
        constexpr uint8_t IN = 0xC0;


        constexpr uint16_t RUN_STATE_INDEX = 0x000F;
        constexpr std::size_t TEXT_LENGTH = 16;

        // Besides the model's initialisation writes.
        constexpr auto SENSOR_REGISTERS = std::to_array<uint16_t>(
        {
            0x3000, 0x3007, 0x3009, 0x300d, 0x300e, 0x300f, 0x3010, 0x3015, 0x3016, 0x301f, 0x3020, 0x3034, 0x3035, 0x3036, 0x3059,
            0x3101, 0x319c, 0x319d, 0x319e, 0x319f, 0x31a0, 0x31a1, 0x31a2, 0x31a3, 0x31a4, 0x31a5,
        });

        constexpr auto CONTROLLER_REGISTERS = std::to_array<uint16_t>({0x0200, 0x0A00, 0x4000, 0x5000, 0x8000, 0xA200, 0xA400, 0xA600, 0xA800});
        constexpr auto READ_REGISTERS = std::to_array<uint16_t>({IDENTITY, 0xfeff});

        bool sensor_register(Model const& model, uint16_t reg)
        {
            return std::ranges::contains(SENSOR_REGISTERS, reg) or std::ranges::contains(model.init, reg, &SensorWrite::reg)
                   or std::ranges::contains(model.setup, reg, &SensorWrite::reg);
        }

        bool allowed(Model const& model, bool announced, uint8_t request_type, VendorRequest request, uint16_t value, uint16_t index,
                     std::size_t length)
        {
            if (request_type == OUT)
            {
                if (length != 0)
                {
                    return false;
                }
                if (request == VendorRequest::run_state)
                {
                    return index == RUN_STATE_INDEX and (value == 0 or value == 1 or value == 3);
                }
                return request == VendorRequest::start and value == 0 and index == 0;
            }
            if (request_type != IN)
            {
                return false;
            }
            switch (request)
            {
                case VendorRequest::key:         { return index == 0 and length == 2; }
                case VendorRequest::stop_status: { return value == 0 and index == 0 and length == 2; }
                case VendorRequest::sensor:      { return announced and length == 1 and value <= 0xff and sensor_register(model, index); }
                case VendorRequest::controller:  { return announced and length == 1 and std::ranges::contains(CONTROLLER_REGISTERS, index); }
                case VendorRequest::read:        { return announced and length == 2 and value == 0 and std::ranges::contains(READ_REGISTERS, index); }
                case VendorRequest::eeprom:      { return index == 0 and length >= 4 and length <= EEPROM_READ_MAX and value + length <= EEPROM_SIZE; }
                case VendorRequest::firmware:
                case VendorRequest::hardware:    { return value == 0 and index == 0 and length == TEXT_LENGTH; }
                case VendorRequest::temperature: { return value == 0 and index == 0 and length == 2; }
                default:          { return false; }
            }
        }

        constexpr milliseconds TIMEOUT{1000};
    }

    VendorRequests::VendorRequests(usb::Usb& usb, Model const& model)
        : usb_{usb}
        , model_{model}
    {
    }

    result<std::size_t> VendorRequests::send(uint8_t request_type, VendorRequest request, uint16_t value, uint16_t index, std::span<uint8_t> data)
    {
        // Checked in release builds too: a request outside the list may write the EEPROM or the firmware, and a register
        // request under the key of an earlier session lands on another register.
        if (not allowed(model_, announced_, request_type, request, value, index, data.size()))
        {
            std::abort();
        }
        auto done = usb_.control({request_type, std::to_underlying(request), value, index}, data, TIMEOUT);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        return *done;
    }

    result<void> VendorRequests::announce_key()
    {
        std::array<uint8_t, 2> status{};
        auto done = send(IN, VendorRequest::key, 0, 0, status);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        if (*done != 1 or status[0] != WRITTEN)
        {
            return make_unexpected(Errc::protocol_error);
        }
        announced_ = true;
        return {};
    }

    result<void> VendorRequests::run_state(RunState state)
    {
        auto done = send(OUT, VendorRequest::run_state, std::to_underlying(state), RUN_STATE_INDEX, {});
        if (not done)
        {
            return std::unexpected(done.error());
        }
        return {};
    }

    result<void> VendorRequests::begin_start()
    {
        auto done = send(OUT, VendorRequest::start, 0, 0, {});
        if (not done)
        {
            return std::unexpected(done.error());
        }
        return {};
    }

    result<void> VendorRequests::end_stop()
    {
        std::array<uint8_t, 2> status{};
        auto done = send(IN, VendorRequest::stop_status, 0, 0, status);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        if (*done != status.size())
        {
            return make_unexpected(Errc::protocol_error);
        }
        return {};
    }

    result<void> VendorRequests::write(VendorRequest request, uint16_t reg, uint16_t value)
    {
        std::array<uint8_t, 1> status{};
        auto done = send(IN, request, value, reg, status);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        if (*done != status.size() or status[0] != WRITTEN)
        {
            return make_unexpected(Errc::protocol_error);
        }
        return {};
    }

    result<void> VendorRequests::sensor(uint16_t reg, uint8_t value)
    {
        return write(VendorRequest::sensor, reg, value);
    }

    result<void> VendorRequests::controller(uint16_t reg, uint16_t value)
    {
        return write(VendorRequest::controller, reg, value);
    }

    result<uint16_t> VendorRequests::read(uint16_t reg)
    {
        std::array<uint8_t, 2> value{};
        auto done = send(IN, VendorRequest::read, 0, reg, value);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        if (*done != value.size())
        {
            return make_unexpected(Errc::protocol_error);
        }
        return load<std::endian::little, uint16_t>(value.data());
    }

    result<void> VendorRequests::eeprom(std::size_t offset, std::span<uint8_t> data)
    {
        auto done = send(IN, VendorRequest::eeprom, static_cast<uint16_t>(offset), 0, data);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        if (*done != data.size())
        {
            return make_unexpected(Errc::protocol_error);
        }
        return {};
    }

    result<std::string> VendorRequests::text(Text which)
    {
        std::array<uint8_t, TEXT_LENGTH> bytes{};
        auto done = send(IN, static_cast<VendorRequest>(std::to_underlying(which)), 0, 0, bytes);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        std::string text{bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(*done)};
        text.resize(std::min(text.size(), text.find('\0')));
        return text;
    }

    result<int16_t> VendorRequests::temperature()
    {
        std::array<uint8_t, 2> value{};
        auto done = send(IN, VendorRequest::temperature, 0, 0, value);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        if (*done != value.size())
        {
            return make_unexpected(Errc::protocol_error);
        }
        return static_cast<int16_t>(load<std::endian::big, uint16_t>(value.data()));
    }
}
