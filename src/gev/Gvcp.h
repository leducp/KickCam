#ifndef KICKCAM_GEV_GVCP_H
#define KICKCAM_GEV_GVCP_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <system_error>

#include "kickcam/Error.h"
#include "kickcam/gev/Discovery.h"

namespace kickcam::gev::gvcp
{
    constexpr uint8_t KEY = 0x42;
    constexpr uint8_t ACK_REQUIRED = 0x01;
    constexpr uint8_t BROADCAST_ACK = 0x10; // DISCOVERY
    constexpr uint8_t EXTENDED_IDS = 0x10;  // PACKETRESEND

    constexpr std::size_t HEADER_SIZE = 8;

    // A datagram that fits the 576-byte IPv4 minimum, IP and UDP headers included.
    constexpr std::size_t MAX_PACKET = 548;

    // Data of a READMEM or WRITEMEM in such a datagram, after the header and the address.
    constexpr std::size_t MAX_MEMORY_BLOCK = MAX_PACKET - HEADER_SIZE - 4;

    // GVCP addresses are 32-bit.
    constexpr uint64_t ADDRESS_SPACE = uint64_t{1} << 32;

    enum class Command : uint16_t
    {
        discovery = 0x0002,
        force_ip = 0x0004,
        packet_resend = 0x0040, // no answer: the resent stream packets are the answer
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

    namespace status
    {
        constexpr uint16_t SUCCESS = 0x0000;
        constexpr uint16_t NOT_IMPLEMENTED = 0x8001;
        constexpr uint16_t INVALID_PARAMETER = 0x8002;
        constexpr uint16_t INVALID_ADDRESS = 0x8003;
        constexpr uint16_t WRITE_PROTECT = 0x8004;
        constexpr uint16_t BAD_ALIGNMENT = 0x8005;
        constexpr uint16_t ACCESS_DENIED = 0x8006;
        constexpr uint16_t BUSY = 0x8007;
        constexpr uint16_t INVALID_HEADER = 0x800E;
        constexpr uint16_t ERROR = 0x8FFF;
    }

    using Packet = std::array<uint8_t, MAX_PACKET>;

    struct Ack
    {
        uint16_t status;
        Command answer;
        uint16_t id;
        std::span<uint8_t const> payload;
    };

    // A command, as a device receives it.
    struct Cmd
    {
        uint8_t flags;
        Command command;
        uint16_t length;                 // as the header says
        uint16_t id;
        std::span<uint8_t const> payload; // shorter than length when the datagram is
    };

    // Returns the command, header and payload, as a view of packet.
    std::span<uint8_t const> encode(Packet& packet, uint8_t flags, Command command, uint16_t id, std::span<uint8_t const> payload);

    // The answer to a command: status, answer, length and id, then payload, as a view of packet.
    std::span<uint8_t const> encode_ack(Packet& packet, uint16_t status, Command answer, uint16_t id, std::span<uint8_t const> payload);

    // protocol_error when the datagram is shorter than its header says.
    result<Ack> decode(std::span<uint8_t const> datagram);

    // protocol_error when the datagram is shorter than a header or lacks the GVCP key.
    result<Cmd> decode_command(std::span<uint8_t const> datagram);

    // The device a DISCOVERY_ACK from that endpoint describes: protocol_error when the payload is short, the status's
    // error when the ack is not a success.
    result<Discovered> decode_discovery(Ack const& ack, Endpoint const& from);

    // PACKETRESEND of the packets first to last of a block on stream channel 0.
    struct Resend
    {
        uint64_t block_id;
        uint32_t first;
        uint32_t last;  // UP_TO_TRAILER asks for every packet up to the trailer
        bool extended;  // 64-bit block ids
    };

    constexpr uint32_t UP_TO_TRAILER = 0xFFFFFFFF;

    // Returns the PACKETRESEND command, with no acknowledge asked: the resent stream packets are the answer.
    std::span<uint8_t const> encode_resend(Packet& packet, uint16_t id, Resend const& resend);

    // protocol_error when the payload is too short, invalid_parameter for a channel other than 0.
    result<Resend> decode_resend(Cmd const& command);

    // The inverse of gencp::status_error: status::ERROR for an error it does not produce.
    uint16_t status_of(std::error_code error);
}

#endif
