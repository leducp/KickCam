#ifndef KICKCAM_U3V_GENCP_H
#define KICKCAM_U3V_GENCP_H

#include <cstddef>
#include <cstdint>
#include <span>

#include "kickcam/Error.h"

// GenCP packets on the USB3 Vision control interface: the "U3VC" prefix, the CCD, then the SCD.
namespace kickcam::u3v
{
    constexpr std::size_t HEADER_SIZE = 12;
    constexpr std::size_t READ_SIZE = HEADER_SIZE + 12;
    constexpr std::size_t WRITE_HEADER_SIZE = HEADER_SIZE + 8;
    constexpr std::size_t MAX_WRITE = 0xFFFF - 8; // the SCD length covers the address

    constexpr uint16_t READMEM = 0x0800;
    constexpr uint16_t WRITEMEM = 0x0802;
    constexpr uint16_t PENDING_ACK = 0x0805;

    constexpr uint16_t STATUS_ERROR = 0x8000;
    constexpr uint16_t STATUS_BUSY = 0x8007;

    // Writes a READMEM command of READ_SIZE bytes at the start of packet.
    void encode_read(std::span<uint8_t> packet, uint16_t id, uint64_t address, uint16_t length);

    // Writes a WRITEMEM command of WRITE_HEADER_SIZE + data.size() bytes, at most MAX_WRITE of data.
    void encode_write(std::span<uint8_t> packet, uint16_t id, uint64_t address, std::span<uint8_t const> data);

    struct Ack
    {
        uint16_t status;
        uint16_t command;
        uint16_t id;
        std::span<uint8_t const> data; // the SCD, a view of the reply
    };

    // Fails with Errc::protocol_error unless the reply has the control prefix and exactly the SCD its length gives.
    result<Ack> decode_ack(std::span<uint8_t const> reply);
}

#endif
