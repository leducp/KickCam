#include <algorithm>
#include <array>
#include <cassert>
#include <string>

#include "GencpStatus.h"
#include "kickcam/Error.h"
#include "kickcam/bytes.h"
#include "gev/Bootstrap.h"
#include "gev/Gvcp.h"

namespace kickcam::gev::gvcp
{
    namespace
    {
        // PACKETRESEND payload: channel index, 16-bit block id (0 with extended ids), first and last packet ids, then
        // the 64-bit block id with extended ids.
        constexpr std::size_t RESEND_SIZE = 12;
        constexpr std::size_t EXTENDED_RESEND_SIZE = 20;

        // Bootstrap strings fill their field without a terminator when they are as long as the field.
        std::string text(std::span<uint8_t const> block, uint32_t offset, uint32_t size)
        {
            auto field = block.subspan(offset, size);
            return {field.begin(), std::ranges::find(field, uint8_t{0})};
        }

        Ipv4 ipv4(std::span<uint8_t const> block, uint32_t offset)
        {
            Ipv4 address;
            std::ranges::copy(block.subspan(offset, address.bytes.size()), address.bytes.begin());
            return address;
        }
    }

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

    result<Cmd> decode_command(std::span<uint8_t const> datagram)
    {
        if (datagram.size() < HEADER_SIZE or datagram[0] != KEY)
        {
            return make_unexpected(Errc::protocol_error);
        }
        uint16_t const length = load<std::endian::big, uint16_t>(&datagram[4]);
        return Cmd{
            .flags = datagram[1],
            .command = static_cast<Command>(load<std::endian::big, uint16_t>(&datagram[2])),
            .length = length,
            .id = load<std::endian::big, uint16_t>(&datagram[6]),
            .payload = datagram.subspan(HEADER_SIZE, std::min<std::size_t>(length, datagram.size() - HEADER_SIZE)),
        };
    }

    result<Discovered> decode_discovery(Ack const& ack, Endpoint const& from)
    {
        if (ack.status != status::SUCCESS)
        {
            return std::unexpected(gencp::status_error(ack.status));
        }
        if (ack.payload.size() < bootstrap::DISCOVERY_SIZE)
        {
            return make_unexpected(Errc::protocol_error);
        }

        using namespace bootstrap;
        auto const block = ack.payload;
        Discovered device;
        device.info.vendor = text(block, MANUFACTURER_NAME, NAME_SIZE);
        device.info.model = text(block, MODEL_NAME, NAME_SIZE);
        device.info.serial = text(block, SERIAL_NUMBER, SERIAL_NUMBER_SIZE);
        device.info.version = text(block, DEVICE_VERSION, DEVICE_VERSION_SIZE);
        device.info.user_name = text(block, USER_DEFINED_NAME, USER_DEFINED_NAME_SIZE);
        std::ranges::copy(block.subspan(MAC_HIGH + 2, 2), device.mac.bytes.begin());
        std::ranges::copy(block.subspan(MAC_LOW, 4), device.mac.bytes.begin() + 2);
        device.control = from;
        device.netmask = ipv4(block, CURRENT_NETMASK);
        device.gateway = ipv4(block, CURRENT_GATEWAY);
        return device;
    }

    std::span<uint8_t const> encode_resend(Packet& packet, uint16_t id, Resend const& resend)
    {
        std::array<uint8_t, EXTENDED_RESEND_SIZE> payload{};
        std::size_t size = RESEND_SIZE;
        uint8_t flags = 0;
        if (resend.extended)
        {
            flags = EXTENDED_IDS;
            store<std::endian::big, uint64_t>(&payload[12], resend.block_id);
            size = EXTENDED_RESEND_SIZE;
        }
        else
        {
            store<std::endian::big, uint16_t>(&payload[2], static_cast<uint16_t>(resend.block_id));
        }
        store<std::endian::big, uint32_t>(&payload[4], resend.first);
        store<std::endian::big, uint32_t>(&payload[8], resend.last);
        return encode(packet, flags, Command::packet_resend, id, std::span{payload}.first(size));
    }

    result<Resend> decode_resend(Cmd const& command)
    {
        Resend resend{};
        resend.extended = (command.flags & EXTENDED_IDS) != 0;
        std::size_t size = RESEND_SIZE;
        if (resend.extended)
        {
            size = EXTENDED_RESEND_SIZE;
        }
        auto const payload = command.payload;
        if (payload.size() < size)
        {
            return make_unexpected(Errc::protocol_error);
        }
        if (load<std::endian::big, uint16_t>(&payload[0]) != 0)
        {
            return make_unexpected(Errc::invalid_parameter);
        }
        resend.block_id = load<std::endian::big, uint16_t>(&payload[2]);
        if (resend.extended)
        {
            resend.block_id = load<std::endian::big, uint64_t>(&payload[12]);
        }
        resend.first = load<std::endian::big, uint32_t>(&payload[4]);
        resend.last = load<std::endian::big, uint32_t>(&payload[8]);
        return resend;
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
