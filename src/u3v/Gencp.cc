#include <algorithm>
#include <cassert>

#include "kickcam/bytes.h"
#include "u3v/Gencp.h"

namespace kickcam::u3v
{
    namespace
    {
        constexpr uint32_t PREFIX = 0x43563355;
        constexpr uint16_t REQUEST_ACK = 0x4000;

        void encode_header(std::span<uint8_t> packet, uint16_t command, std::size_t length, uint16_t id, uint64_t address)
        {
            assert(packet.size() >= WRITE_HEADER_SIZE and length <= 0xFFFF);
            store<std::endian::little, uint32_t>(packet.data(), PREFIX);
            store<std::endian::little, uint16_t>(packet.data() + 4, REQUEST_ACK);
            store<std::endian::little, uint16_t>(packet.data() + 6, command);
            store<std::endian::little, uint16_t>(packet.data() + 8, static_cast<uint16_t>(length));
            store<std::endian::little, uint16_t>(packet.data() + 10, id);
            store<std::endian::little, uint64_t>(packet.data() + 12, address);
        }
    }

    void encode_read(std::span<uint8_t> packet, uint16_t id, uint64_t address, uint16_t length)
    {
        assert(packet.size() >= READ_SIZE);
        encode_header(packet, READMEM, READ_SIZE - HEADER_SIZE, id, address);
        store<std::endian::little, uint16_t>(packet.data() + 20, 0);
        store<std::endian::little, uint16_t>(packet.data() + 22, length);
    }

    void encode_write(std::span<uint8_t> packet, uint16_t id, uint64_t address, std::span<uint8_t const> data)
    {
        assert(data.size() <= MAX_WRITE and packet.size() >= WRITE_HEADER_SIZE + data.size());
        encode_header(packet, WRITEMEM, WRITE_HEADER_SIZE - HEADER_SIZE + data.size(), id, address);
        std::ranges::copy(data, packet.begin() + WRITE_HEADER_SIZE);
    }

    result<Ack> decode_ack(std::span<uint8_t const> reply)
    {
        if (reply.size() < HEADER_SIZE or load<std::endian::little, uint32_t>(reply.data()) != PREFIX
            or load<std::endian::little, uint16_t>(reply.data() + 8) != reply.size() - HEADER_SIZE)
        {
            return make_unexpected(Errc::protocol_error);
        }
        return Ack{load<std::endian::little, uint16_t>(reply.data() + 4), load<std::endian::little, uint16_t>(reply.data() + 6),
                   load<std::endian::little, uint16_t>(reply.data() + 10), reply.subspan(HEADER_SIZE)};
    }
}
