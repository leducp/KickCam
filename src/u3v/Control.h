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

    // One GenCP transaction at a time. Recover the channel after a missing, malformed or unexpected reply or a stall.
    // Return Errc::timeout or Errc::protocol_error, or the recovery error if recovery fails. Never resend a write
    // because it may already have taken effect. A command whose PENDING_ACK extensions add up to more than 65535 ms
    // times out.
    class Control
    {
    public:
        Control(usb::Usb& usb, uint8_t command, uint8_t ack, uint16_t packet_size);

        // Halts and clears both endpoints, then reads the GenCP Version with request id 0.
        result<uint32_t> resync();

        // Capped at the GenCP maximum of 300 ms.
        void set_response_time(milliseconds time);

        // The device's maximum command and acknowledge sizes: at least a READMEM, more than a header.
        void set_limits(uint32_t max_command, uint32_t max_ack);
        std::size_t max_read() const;

        // Splits reads and writes at the transfer limits. Address wrap returns Errc::invalid_address.
        result<void> read(uint64_t address, std::span<uint8_t> data);
        result<void> write(uint64_t address, std::span<uint8_t const> data);

    private:
        uint16_t next_id();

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
