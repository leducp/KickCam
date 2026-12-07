#ifndef KICKCAM_U3V_BOOTSTRAP_H
#define KICKCAM_U3V_BOOTSTRAP_H

#include <cstdint>

// Bootstrap registers, little-endian. SBRM, SIRM and EIRM offsets are from the addresses the device reports.
namespace kickcam::u3v::bootstrap
{
    constexpr uint64_t GENCP_VERSION = 0x0000;
    constexpr uint64_t DEVICE_CAPABILITY = 0x01C4;
    constexpr uint64_t RESPONSE_TIME = 0x01CC;
    constexpr uint64_t MANIFEST = 0x01D0;
    constexpr uint64_t SBRM = 0x01D8;

    constexpr uint64_t U3V_VERSION = 0x00;
    constexpr uint64_t U3VCP_CAPABILITY = 0x04;
    constexpr uint64_t MAX_COMMAND = 0x14;
    constexpr uint64_t MAX_ACK = 0x18;
    constexpr uint64_t STREAM_CHANNELS = 0x1C;
    constexpr uint64_t SIRM = 0x20;
    constexpr uint64_t EIRM = 0x2C;

    constexpr uint64_t SI_CONTROL = 0x04;
    constexpr uint64_t EI_CONTROL = 0x00;

    constexpr uint64_t CAPABILITY_SBRM = 1u << 9;
    // From GenCP 1.3: no access privilege, timestamp, ASCII strings, SBRM, length_written in write replies.
    constexpr uint64_t CAPABILITY_MASK = 0xAFA;
    constexpr uint64_t CAPABILITY_REQUIRED = 0xA08;

    constexpr uint64_t SIRM_AVAILABLE = 1u << 0;
    constexpr uint64_t EIRM_AVAILABLE = 1u << 1;
}

#endif
