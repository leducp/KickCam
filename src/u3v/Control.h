#ifndef KICKCAM_U3V_CONTROL_H
#define KICKCAM_U3V_CONTROL_H

#include <cstdint>
#include <span>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "u3v/Gencp.h"
#include "usb/Usb.h"

namespace kickcam::u3v
{
    // SET_FEATURE(ENDPOINT_HALT); usb::Usb::clear_halt() clears it.
    result<void> halt(usb::Usb& usb, uint8_t endpoint);

    // GenCP on the control interface, one transaction at a time. A missing, malformed or out-of-step reply, or a stall,
    // resynchronizes the channel before the call fails with Errc::timeout or Errc::protocol_error; a failed
    // resynchronization gives its own error. A write is never sent twice: one that fails may have taken effect.
    class Control
    {
    public:
        Control(usb::Usb& usb, uint8_t command, uint8_t ack, uint16_t packet_size);

        // Halts and clears both endpoints, then reads the GenCP Version with request id 0.
        result<uint32_t> resync();

        // The device's Maximum Device Response Time.
        void set_response_time(milliseconds time);

        // The device's maximum command and acknowledge sizes: at least a READMEM, more than a header.
        void set_limits(uint32_t max_command, uint32_t max_ack);

        // Any address and size, split at the transfer limits. Fails with Errc::invalid_address when the span wraps.
        result<void> read(uint64_t address, std::span<uint8_t> data);
        result<void> write(uint64_t address, std::span<uint8_t const> data);

    private:
        uint16_t next_id();

        // The final reply to the command in command_, after any PENDING_ACK; fails only when the channel is out of step.
        result<Ack> exchange(std::size_t size, uint16_t command, uint16_t id, std::size_t expected);

        // The data of a successful reply, a warning included.
        result<std::span<uint8_t const>> transact(std::size_t size, uint16_t command, uint16_t id, std::size_t expected);

        std::unexpected<std::error_code> fail(std::error_code error);

        usb::Usb& usb_;
        uint8_t command_endpoint_;
        uint8_t ack_endpoint_;
        uint16_t packet_size_;
        milliseconds timeout_;
        std::size_t max_read_;
        std::size_t max_write_;
        std::vector<uint8_t> command_;
        std::vector<uint8_t> reply_;
        uint16_t id_{0};
    };
}

#endif
