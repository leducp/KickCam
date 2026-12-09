#include <algorithm>
#include <array>
#include <cassert>
#include <cstdlib>

#include "playerone/VendorRequests.h"

namespace kickcam::playerone
{
    namespace
    {
        constexpr uint8_t OUT = 0x40;
        constexpr uint8_t IN = 0xC0;

        constexpr uint8_t STREAM = 0xA0;
        constexpr uint8_t SENSOR = 0xB0;
        constexpr uint8_t SENSOR_BURST = 0xB1;
        constexpr uint8_t ATTENUATOR = 0xB3;
        constexpr uint8_t CONTROLLER = 0xC0;
        constexpr uint8_t CONTROLLER_BURST = 0xC1;
        constexpr uint8_t CONTROLLER_READ = 0xC2;

        constexpr uint16_t ATTENUATOR_INDEX = 0xB24C;
        constexpr uint8_t LATCH = 0x01;
        constexpr uint8_t COOLER = 0x25;

        struct Allowed
        {
            uint8_t request_type;
            uint8_t request;
            std::size_t min_length;
            std::size_t max_length;
        };

        constexpr std::array<Allowed, 10> ALLOWED
        {{
            {OUT, STREAM, 0, 0},
            {OUT, SENSOR, 0, 0},
            {OUT, SENSOR_BURST, 2, 4},
            {OUT, ATTENUATOR, 0, 0},
            {OUT, CONTROLLER, 0, 0},
            {OUT, CONTROLLER_BURST, 2, 8},
            {IN, CONTROLLER_READ, 1, 5},
            {IN, BRIDGE_VERSION, 1, 1},
            {IN, SERIAL_NUMBER, 20, 20},
            {IN, TEMPERATURES, 8, 8},
        }};

        bool allowed(uint8_t request_type, uint8_t request, uint16_t value, uint16_t index, std::size_t length)
        {
            if (request == ATTENUATOR and index != ATTENUATOR_INDEX)
            {
                return false;
            }
            if (request == CONTROLLER and index == COOLER and value != 0)
            {
                return false;
            }
            for (Allowed const& entry : ALLOWED)
            {
                if (entry.request_type == request_type and entry.request == request and length >= entry.min_length
                    and length <= entry.max_length)
                {
                    return true;
                }
            }
            return false;
        }

        constexpr milliseconds TIMEOUT{500};
    }

    VendorRequests::VendorRequests(usb::Usb& usb)
        : usb_{usb}
    {
    }

    result<void> VendorRequests::send(uint8_t request_type, uint8_t request, uint16_t value, uint16_t index, std::span<uint8_t> data)
    {
        // Keep the request check active in release builds. Other Saturn-C SQR requests can write flash or reset the
        // camera.
        if (not allowed(request_type, request, value, index, data.size()))
        {
            std::abort();
        }
        usb::Setup const setup{request_type, request, value, index};
        auto done = usb_.control(setup, data, TIMEOUT);
        // The Saturn-C SQR can time out on a long read and succeed on retry.
        if (not done and done.error() == Errc::timeout)
        {
            done = usb_.control(setup, data, TIMEOUT);
        }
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

    result<void> VendorRequests::sensor(uint16_t reg, uint8_t value)
    {
        return send(OUT, SENSOR, value, reg, {});
    }

    result<void> VendorRequests::sensor_burst(uint16_t reg, std::span<uint8_t const> values)
    {
        std::array<uint8_t, 4> data{};
        assert(values.size() <= data.size());
        std::ranges::copy(values, data.begin());
        return send(OUT, SENSOR_BURST, 0, reg, std::span{data}.first(values.size()));
    }

    result<void> VendorRequests::controller(uint8_t reg, uint8_t value)
    {
        return send(OUT, CONTROLLER, value, reg, {});
    }

    result<void> VendorRequests::controller_burst(uint8_t reg, std::span<uint8_t const> values)
    {
        std::array<uint8_t, 8> data{};
        assert(values.size() <= data.size());
        std::ranges::copy(values, data.begin());
        auto done = controller(LATCH, 1);
        if (not done)
        {
            return done;
        }
        done = send(OUT, CONTROLLER_BURST, 0, reg, std::span{data}.first(values.size()));
        auto unlatched = controller(LATCH, 0);
        if (done)
        {
            done = unlatched;
        }
        return done;
    }

    result<void> VendorRequests::controller_read(uint8_t reg, std::span<uint8_t> values)
    {
        return send(IN, CONTROLLER_READ, 0, reg, values);
    }

    result<void> VendorRequests::attenuator(uint8_t value)
    {
        return send(OUT, ATTENUATOR, value, ATTENUATOR_INDEX, {});
    }

    result<void> VendorRequests::stream(bool enable)
    {
        uint16_t value = 0;
        if (enable)
        {
            value = 1;
        }
        return send(OUT, STREAM, value, 0, {});
    }

    result<void> VendorRequests::read(uint8_t request, std::span<uint8_t> data)
    {
        return send(IN, request, 0, 0, data);
    }
}
