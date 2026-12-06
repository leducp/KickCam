#include "playerone/helpers.h"

namespace kickcam
{
    Wire& Wire::sensor(uint16_t reg, uint8_t value)
    {
        requests.push_back({0x40, 0xB0, value, reg, {}});
        return *this;
    }

    Wire& Wire::sensor_burst(uint16_t reg, std::initializer_list<uint8_t> values)
    {
        requests.push_back({0x40, 0xB1, 0, reg, values});
        return *this;
    }

    Wire& Wire::controller(uint8_t reg, uint8_t value)
    {
        requests.push_back({0x40, 0xC0, value, reg, {}});
        return *this;
    }

    Wire& Wire::controller_burst(uint8_t reg, std::initializer_list<uint8_t> values)
    {
        controller(0x01, 0x01);
        requests.push_back({0x40, 0xC1, 0, reg, values});
        return controller(0x01, 0x00);
    }

    Wire& Wire::attenuator(uint8_t value)
    {
        requests.push_back({0x40, 0xB3, value, 0xB24C, {}});
        return *this;
    }

    Wire& Wire::stream(bool enable)
    {
        uint16_t value = 0;
        if (enable)
        {
            value = 1;
        }
        requests.push_back({0x40, 0xA0, value, 0, {}});
        return *this;
    }

    Wire& Wire::read(uint8_t request, uint16_t index, std::size_t length)
    {
        requests.push_back({0xC0, request, 0, index, std::vector<uint8_t>(length)});
        return *this;
    }
}
