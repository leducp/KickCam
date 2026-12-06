#ifndef KICKCAM_TESTS_UNIT_PLAYERONE_HELPERS_H
#define KICKCAM_TESTS_UNIT_PLAYERONE_HELPERS_H

#include <cstdint>
#include <initializer_list>
#include <vector>

#include "common/FakePlayerOne.h"

namespace kickcam
{
    // Requests as the camera sees them.
    struct Wire
    {
        std::vector<UsbRequest> requests;

        Wire& sensor(uint16_t reg, uint8_t value);
        Wire& sensor_burst(uint16_t reg, std::initializer_list<uint8_t> values);
        Wire& controller(uint8_t reg, uint8_t value);
        Wire& controller_burst(uint8_t reg, std::initializer_list<uint8_t> values); // with the latch
        Wire& attenuator(uint8_t value);
        Wire& stream(bool enable);
        Wire& read(uint8_t request, uint16_t index, std::size_t length);
    };
}

#endif
