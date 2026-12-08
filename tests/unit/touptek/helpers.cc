#include "touptek/helpers.h"

namespace kickcam::touptek
{
    Wire& Wire::key()
    {
        requests.push_back({0xC0, 0x16, 0, 0, {0, 0}});
        return *this;
    }

    Wire& Wire::run_state(uint16_t state)
    {
        requests.push_back({0x40, 0x01, state, 0x000F, {}});
        return *this;
    }

    Wire& Wire::begin_start()
    {
        requests.push_back({0x40, 0x25, 0, 0, {}});
        return *this;
    }

    Wire& Wire::end_stop()
    {
        requests.push_back({0xC0, 0x17, 0, 0, {0, 0}});
        return *this;
    }

    Wire& Wire::sensor(uint16_t reg, uint8_t value)
    {
        requests.push_back({0xC0, 0x26, value, reg, {0}});
        return *this;
    }

    Wire& Wire::sensor16(uint16_t reg, uint16_t value)
    {
        return sensor(reg, static_cast<uint8_t>(value)).sensor(static_cast<uint16_t>(reg + 1), static_cast<uint8_t>(value >> 8));
    }

    Wire& Wire::controller(uint16_t reg, uint16_t value)
    {
        requests.push_back({0xC0, 0x0B, value, reg, {0}});
        return *this;
    }

    Wire& Wire::read(uint16_t reg)
    {
        requests.push_back({0xC0, 0x0A, 0, reg, {0, 0}});
        return *this;
    }

    Wire& Wire::eeprom(uint16_t offset, std::size_t length)
    {
        requests.push_back({0xC0, 0x20, offset, 0, std::vector<uint8_t>(length)});
        return *this;
    }

    Wire& Wire::text(uint8_t request)
    {
        requests.push_back({0xC0, request, 0, 0, std::vector<uint8_t>(16)});
        return *this;
    }
}
