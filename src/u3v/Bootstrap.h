#ifndef KICKCAM_U3V_BOOTSTRAP_H
#define KICKCAM_U3V_BOOTSTRAP_H

#include <cstdint>

// USB3 Vision bootstrap registers are little-endian. SBRM, SIRM and EIRM offsets use device-reported bases.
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

    constexpr uint64_t SI_INFO = 0x00;
    constexpr uint64_t SI_CONTROL = 0x04;
    constexpr uint64_t SI_REQUIRED_PAYLOAD = 0x08;
    constexpr uint64_t SI_REQUIRED_LEADER = 0x10;
    constexpr uint64_t SI_REQUIRED_TRAILER = 0x14;
    constexpr uint64_t SI_MAXIMUM_LEADER = 0x18;
    constexpr uint64_t SI_TRANSFER_SIZE = 0x1C;
    constexpr uint64_t SI_TRANSFER_COUNT = 0x20;
    constexpr uint64_t SI_FINAL_TRANSFER1 = 0x24;
    constexpr uint64_t SI_FINAL_TRANSFER2 = 0x28;
    constexpr uint64_t SI_MAXIMUM_TRAILER = 0x2C;
    constexpr uint64_t SI_SUPPORTED_MODES = 0x30;
    constexpr uint64_t SI_PAYLOAD_MODE = 0x34;
    constexpr uint64_t EI_CONTROL = 0x00;

    // Bytes from each base to the end of the last register read or written.
    constexpr uint64_t SBRM_SPAN = EIRM + 8;
    constexpr uint64_t SIRM_SPAN = SI_PAYLOAD_MODE + 4;
    constexpr uint64_t EIRM_SPAN = EI_CONTROL + 4;

    constexpr uint64_t SI_ADDITIONAL_MODES = 1u << 0;
    constexpr uint64_t PAYLOAD_MODE_STANDARD = 1u << 0;

    constexpr uint64_t CAPABILITY_SBRM = 1u << 9;
    // From GenCP 1.3: no access privilege, timestamp, ASCII strings, SBRM, length_written in write replies.
    constexpr uint64_t CAPABILITY_MASK = 0xAFA;
    constexpr uint64_t CAPABILITY_REQUIRED = 0xA08;

    constexpr uint64_t SIRM_AVAILABLE = 1u << 0;
    constexpr uint64_t EIRM_AVAILABLE = 1u << 1;
}

#endif
