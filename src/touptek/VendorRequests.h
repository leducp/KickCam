#ifndef KICKCAM_TOUPTEK_VENDOR_REQUESTS_H
#define KICKCAM_TOUPTEK_VENDOR_REQUESTS_H

#include <cstdint>
#include <span>
#include <string>
#include <utility>

#include "kickcam/Error.h"
#include "touptek/Model.h"
#include "usb/Usb.h"

namespace kickcam::touptek
{
    enum class RunState : uint16_t
    {
        stopped = 0,
        reset = 1,
        streaming = 3,
    };

    // The vendor requests (bRequest), as the protocol spec names them.
    enum class VendorRequest : uint8_t
    {
        run_state = 0x01,
        read = 0x0A,
        controller = 0x0B,
        key = 0x16,
        stop_status = 0x17,
        firmware = 0x1E,
        hardware = 0x1F,
        eeprom = 0x20,
        start = 0x25,
        sensor = 0x26,
        temperature = 0x28,
    };

    // The status byte a register write answers.
    constexpr uint8_t WRITTEN = 0x08;

    enum class Text : uint8_t
    {
        firmware = std::to_underlying(VendorRequest::firmware),
        hardware = std::to_underlying(VendorRequest::hardware),
    };

    constexpr uint16_t IDENTITY = 0xffff;
    constexpr std::size_t EEPROM_SIZE = 8192;
    constexpr std::size_t EEPROM_READ_MAX = 4096;

    // The only path to the camera. Every request is checked against an allowlist before it is sent: unknown
    // requests, register addresses outside the known map and any OUT request with data stay impossible to send.
    // The register requests go in clear: the session key is 0.
    class VendorRequests
    {
    public:
        VendorRequests(usb::Usb& usb, Model const& model);

        // Before any register request of the session: the camera keeps the key of the previous session.
        result<void> announce_key();
        result<void> run_state(RunState state);
        result<void> begin_start();
        result<void> end_stop();

        result<void> sensor(uint16_t reg, uint8_t value);
        result<void> controller(uint16_t reg, uint16_t value);
        result<uint16_t> read(uint16_t reg);

        result<void> eeprom(std::size_t offset, std::span<uint8_t> data);
        result<std::string> text(Text which);
        // In 1/256 degree C.
        result<int16_t> temperature();

    private:
        result<std::size_t> send(uint8_t request_type, VendorRequest request, uint16_t value, uint16_t index, std::span<uint8_t> data);
        result<void> write(VendorRequest request, uint16_t reg, uint16_t value);

        usb::Usb& usb_;
        Model const& model_;
        bool announced_{false};
    };
}

#endif
