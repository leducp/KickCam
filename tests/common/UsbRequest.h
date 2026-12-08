#ifndef KICKCAM_TESTS_COMMON_USB_REQUEST_H
#define KICKCAM_TESTS_COMMON_USB_REQUEST_H

#include <cstdint>
#include <vector>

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

        bool operator==(UsbRequest const&) const = default;
    };
}

#endif
