#include <algorithm>
#include <cassert>

#include "kickcam/Error.h"
#include "kickcam/bytes.h"
#include "gev/Gvcp.h"

namespace kickcam::gev::gvcp
{
    std::span<uint8_t const> encode(Packet& packet, uint8_t flags, Command command, uint16_t id, std::span<uint8_t const> payload)
    {
        assert(payload.size() <= packet.size() - HEADER_SIZE);
        packet[0] = KEY;
        packet[1] = flags;
        store<std::endian::big, uint16_t>(&packet[2], static_cast<uint16_t>(command));
        store<std::endian::big, uint16_t>(&packet[4], static_cast<uint16_t>(payload.size()));
        store<std::endian::big, uint16_t>(&packet[6], id);
        std::ranges::copy(payload, packet.begin() + HEADER_SIZE);
        return std::span{packet}.first(HEADER_SIZE + payload.size());
    }

    std::optional<Ack> decode(std::span<uint8_t const> datagram)
    {
        if (datagram.size() < HEADER_SIZE)
        {
            return std::nullopt;
        }
        uint16_t const length = load<std::endian::big, uint16_t>(&datagram[4]);
        if (datagram.size() < HEADER_SIZE + length)
        {
            return std::nullopt;
        }
        return Ack{
            .status = load<std::endian::big, uint16_t>(&datagram[0]),
            .answer = static_cast<Command>(load<std::endian::big, uint16_t>(&datagram[2])),
            .id = load<std::endian::big, uint16_t>(&datagram[6]),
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
