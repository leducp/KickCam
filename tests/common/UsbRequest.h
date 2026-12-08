#ifndef KICKCAM_TESTS_COMMON_USB_REQUEST_H
#define KICKCAM_TESTS_COMMON_USB_REQUEST_H

#include <cstdint>
#include <vector>

#include "kickcam/duration.h"

namespace kickcam
{
    // A control transfer as a fake USB device records it.
    struct UsbRequest
    {
        uint8_t request_type;
        uint8_t request;
        uint16_t value;
        uint16_t index;
        std::vector<uint8_t> data;
        steady_clock::time_point at{}; // when the fake took it; expected sequences leave it out

        bool operator==(UsbRequest const& other) const
        {
            return request_type == other.request_type and request == other.request and value == other.value
                   and index == other.index and data == other.data;
        }
    };
}

#endif
