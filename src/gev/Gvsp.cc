#include "kickcam/bytes.h"
#include "gev/Gvsp.h"

namespace kickcam::gev::gvsp
{
    namespace
    {
        constexpr uint8_t EXTENDED_IDS = 0x80;
        constexpr uint8_t FORMAT = 0x0F;
        constexpr std::size_t TIMESTAMP_LEADER_SIZE = 12;
        constexpr std::size_t IMAGE_LEADER_SIZE = 36;
    }

    std::optional<Packet> decode(std::span<uint8_t const> datagram)
    {
        if (datagram.size() < LEGACY_HEADER_SIZE)
        {
            return std::nullopt;
        }
        Packet packet{};
        packet.status = load<std::endian::big, uint16_t>(&datagram[0]);
        packet.format = static_cast<Format>(datagram[4] & FORMAT);
        packet.extended = (datagram[4] & EXTENDED_IDS) != 0;
        if (packet.extended)
        {
            if (datagram.size() < EXTENDED_HEADER_SIZE)
            {
                return std::nullopt;
            }
            packet.block_id = load<std::endian::big, uint64_t>(&datagram[8]);
            packet.packet_id = load<std::endian::big, uint32_t>(&datagram[16]);
            packet.data = datagram.subspan(EXTENDED_HEADER_SIZE);
            return packet;
        }
        packet.block_id = load<std::endian::big, uint16_t>(&datagram[2]);
        packet.packet_id = load<std::endian::big>(datagram.subspan(5, 3));
        packet.data = datagram.subspan(LEGACY_HEADER_SIZE);
        return packet;
    }

    std::optional<Leader> decode_leader(std::span<uint8_t const> data)
    {
        if (data.size() < TIMESTAMP_LEADER_SIZE)
        {
            return std::nullopt;
        }
        // 16 bits of field information, unused here, open every leader.
        Leader leader{};
        leader.payload_type = load<std::endian::big, uint16_t>(&data[2]);
        leader.timestamp = load<std::endian::big, uint64_t>(&data[4]);
        if ((leader.payload_type & 0x3FFF) != IMAGE)
        {
            return leader;
        }
        if (data.size() < IMAGE_LEADER_SIZE)
        {
            return std::nullopt;
        }
        leader.pixel_format = load<std::endian::big, uint32_t>(&data[12]);
        leader.width = load<std::endian::big, uint32_t>(&data[16]);
        leader.height = load<std::endian::big, uint32_t>(&data[20]);
        leader.offset_x = load<std::endian::big, uint32_t>(&data[24]);
        leader.offset_y = load<std::endian::big, uint32_t>(&data[28]);
        leader.padding_x = load<std::endian::big, uint16_t>(&data[32]);
        leader.padding_y = load<std::endian::big, uint16_t>(&data[34]);
        return leader;
    }
}
