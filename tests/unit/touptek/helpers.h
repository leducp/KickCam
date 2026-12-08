#ifndef KICKCAM_TESTS_UNIT_TOUPTEK_HELPERS_H
#define KICKCAM_TESTS_UNIT_TOUPTEK_HELPERS_H

#include <cstddef>
#include <cstdint>
#include <vector>

#include "common/FakeTouptek.h"

namespace kickcam::touptek
{
    // VendorRequests as the camera sees them, under key 0.
    struct Wire
    {
        std::vector<UsbRequest> requests;

        Wire& key();
        Wire& run_state(uint16_t state);
        Wire& begin_start();
        Wire& end_stop();
        Wire& sensor(uint16_t reg, uint8_t value);
        Wire& sensor16(uint16_t reg, uint16_t value);
        Wire& controller(uint16_t reg, uint16_t value);
        Wire& read(uint16_t reg);
        Wire& eeprom(uint16_t offset, std::size_t length);
        Wire& text(uint8_t request);
    };
}

#endif
