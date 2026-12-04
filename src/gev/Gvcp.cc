#include <algorithm>
#include <cassert>

#include "kickcam/Error.h"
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

    std::error_code status_error(uint16_t status)
    {
        switch (status)
        {
            case 0x8001: { return Errc::not_implemented; }
            case 0x8002: { return Errc::invalid_parameter; }
            case 0x8003: { return Errc::invalid_address; }
            case 0x8004: { return Errc::write_protect; }
            case 0x8005: { return Errc::bad_alignment; }
            case 0x8006: { return Errc::access_denied; }
            case 0x8007: { return Errc::busy; }
            default:     { return Errc::device_error; }
        }
    }
}
