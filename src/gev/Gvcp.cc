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

    std::span<uint8_t const> encode_ack(Packet& packet, uint16_t status, Command answer, uint16_t id, std::span<uint8_t const> payload)
    {
        assert(payload.size() <= packet.size() - HEADER_SIZE);
        store<std::endian::big, uint16_t>(&packet[0], status);
        store<std::endian::big, uint16_t>(&packet[2], static_cast<uint16_t>(answer));
        store<std::endian::big, uint16_t>(&packet[4], static_cast<uint16_t>(payload.size()));
        store<std::endian::big, uint16_t>(&packet[6], id);
        std::ranges::copy(payload, packet.begin() + HEADER_SIZE);
        return std::span{packet}.first(HEADER_SIZE + payload.size());
    }

    result<Ack> decode(std::span<uint8_t const> datagram)
    {
        if (datagram.size() < HEADER_SIZE)
        {
            return make_unexpected(Errc::protocol_error);
        }
        uint16_t const length = load<std::endian::big, uint16_t>(&datagram[4]);
        if (datagram.size() < HEADER_SIZE + length)
        {
            return make_unexpected(Errc::protocol_error);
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
            case status::NOT_IMPLEMENTED:   { return Errc::not_implemented; }
            case status::INVALID_PARAMETER: { return Errc::invalid_parameter; }
            case status::INVALID_ADDRESS:   { return Errc::invalid_address; }
            case status::WRITE_PROTECT:     { return Errc::write_protect; }
            case status::BAD_ALIGNMENT:     { return Errc::bad_alignment; }
            case status::ACCESS_DENIED:     { return Errc::access_denied; }
            case status::BUSY:              { return Errc::busy; }
            default:                        { return Errc::device_error; }
        }
    }

    uint16_t status_of(std::error_code error)
    {
        if (error.category() != error_category())
        {
            return status::ERROR;
        }
        switch (static_cast<Errc>(error.value()))
        {
            case Errc::not_implemented:   { return status::NOT_IMPLEMENTED; }
            case Errc::invalid_parameter: { return status::INVALID_PARAMETER; }
            case Errc::invalid_address:   { return status::INVALID_ADDRESS; }
            case Errc::write_protect:     { return status::WRITE_PROTECT; }
            case Errc::bad_alignment:     { return status::BAD_ALIGNMENT; }
            case Errc::access_denied:     { return status::ACCESS_DENIED; }
            case Errc::busy:              { return status::BUSY; }
            default:                      { return status::ERROR; }
        }
    }
}
