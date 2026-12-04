#ifndef KICKCAM_GEV_GVCP_H
#define KICKCAM_GEV_GVCP_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <system_error>

namespace kickcam::gev::gvcp
{
    constexpr uint8_t KEY = 0x42;
    constexpr uint8_t ACK_REQUIRED = 0x01;
    constexpr uint8_t BROADCAST_ACK = 0x10;

    constexpr std::size_t HEADER_SIZE = 8;

    // A datagram that fits the 576-byte IPv4 minimum, IP and UDP headers included.
    constexpr std::size_t MAX_PACKET = 548;

    enum class Command : uint16_t
    {
        discovery = 0x0002,
        discovery_ack = 0x0003,
        read_reg = 0x0080,
        read_reg_ack = 0x0081,
        write_reg = 0x0082,
        write_reg_ack = 0x0083,
        read_mem = 0x0084,
        read_mem_ack = 0x0085,
        write_mem = 0x0086,
        write_mem_ack = 0x0087,
        pending_ack = 0x0089,
    };

    using Packet = std::array<uint8_t, MAX_PACKET>;

    struct Ack
    {
        uint16_t status;
        Command answer;
        uint16_t id;
        std::span<uint8_t const> payload;
    };

    uint16_t load16(uint8_t const* bytes);
    uint32_t load32(uint8_t const* bytes);
    void store16(uint8_t* bytes, uint16_t value);
    void store32(uint8_t* bytes, uint32_t value);

    // Returns the command, header and payload, as a view of packet.
    std::span<uint8_t const> encode(Packet& packet, uint8_t flags, Command command, uint16_t id, std::span<uint8_t const> payload);

    // Empty when the datagram is shorter than its header says.
    std::optional<Ack> decode(std::span<uint8_t const> datagram);

    // Maps a non-zero status to the KickCam error category.
    std::error_code status_error(uint16_t status);
}

#endif
