#ifndef KICKCAM_PLAYERONE_REQUESTS_H
#define KICKCAM_PLAYERONE_REQUESTS_H

#include <cstdint>
#include <span>

#include "kickcam/Error.h"
#include "usb/Usb.h"

namespace kickcam::playerone
{
    // Readable with read(): firmware version of the USB bridge (1 byte), serial number (20), temperatures (8).
    constexpr uint8_t BRIDGE_VERSION = 0xA2;
    constexpr uint8_t SERIAL_NUMBER = 0xA3;
    constexpr uint8_t TEMPERATURES = 0xA8;

    // The only path to the camera. Every request is checked against an allowlist before it is sent: flash writes,
    // flash erase, resets and the guide port must stay impossible to send.
    class Requests
    {
    public:
        Requests(usb::Usb& usb);

        result<void> sensor(uint16_t reg, uint8_t value);
        result<void> sensor_burst(uint16_t reg, std::span<uint8_t const> values); // 2 or 4 bytes
        result<void> controller(uint8_t reg, uint8_t value);
        result<void> controller_burst(uint8_t reg, std::span<uint8_t const> values); // 2 to 8 bytes, latched
        result<void> controller_read(uint8_t reg, std::span<uint8_t> values);        // 1 to 5 bytes
        result<void> attenuator(uint8_t value);
        result<void> stream(bool enable);
        result<void> read(uint8_t request, std::span<uint8_t> data);

    private:
        result<void> send(uint8_t request_type, uint8_t request, uint16_t value, uint16_t index, std::span<uint8_t> data);

        usb::Usb& usb_;
    };
}

#endif
