#include <algorithm>
#include <cassert>

#include "gev/Gvcp.h"

namespace kickcam::gev::gvcp
{
    uint16_t load16(uint8_t const* bytes)
    {
        return static_cast<uint16_t>((bytes[0] << 8) | bytes[1]);
    }

    uint32_t load32(uint8_t const* bytes)
    {
        return (uint32_t{bytes[0]} << 24) | (uint32_t{bytes[1]} << 16) | (uint32_t{bytes[2]} << 8) | bytes[3];
    }

    void store16(uint8_t* bytes, uint16_t value)
    {
        bytes[0] = static_cast<uint8_t>(value >> 8);
        bytes[1] = static_cast<uint8_t>(value);
    }

    void store32(uint8_t* bytes, uint32_t value)
    {
        bytes[0] = static_cast<uint8_t>(value >> 24);
        bytes[1] = static_cast<uint8_t>(value >> 16);
        bytes[2] = static_cast<uint8_t>(value >> 8);
        bytes[3] = static_cast<uint8_t>(value);
    }

    std::span<uint8_t const> encode(Packet& packet, uint8_t flags, Command command, uint16_t id, std::span<uint8_t const> payload)
    {
        assert(payload.size() <= packet.size() - HEADER_SIZE);
        packet[0] = KEY;
        packet[1] = flags;
        store16(&packet[2], static_cast<uint16_t>(command));
        store16(&packet[4], static_cast<uint16_t>(payload.size()));
        store16(&packet[6], id);
        std::ranges::copy(payload, packet.begin() + HEADER_SIZE);
        return std::span{packet}.first(HEADER_SIZE + payload.size());
    }

    std::optional<Ack> decode(std::span<uint8_t const> datagram)
    {
        if (datagram.size() < HEADER_SIZE)
        {
            return std::nullopt;
        }
        uint16_t const length = load16(&datagram[4]);
        if (datagram.size() < HEADER_SIZE + length)
        {
            return std::nullopt;
        }
        return Ack{
            .status = load16(&datagram[0]),
            .answer = static_cast<Command>(load16(&datagram[2])),
            .id = load16(&datagram[6]),
            .payload = datagram.subspan(HEADER_SIZE, length),
        };
    }
}
