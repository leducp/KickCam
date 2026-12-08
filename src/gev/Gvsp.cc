#include <algorithm>
#include <cassert>

#include "kickcam/Error.h"
#include "kickcam/bytes.h"
#include "gev/Gvsp.h"

namespace kickcam::gev::gvsp
{
    namespace
    {
        constexpr uint8_t EXTENDED_IDS = 0x80;
        constexpr uint8_t FORMAT = 0x0F;
        constexpr std::size_t TIMESTAMP_LEADER_SIZE = 12;
    }

    result<Packet> decode(std::span<uint8_t const> datagram)
    {
        if (datagram.size() < LEGACY_HEADER_SIZE)
        {
            return make_unexpected(Errc::protocol_error);
        }
        Packet packet{};
        packet.status = load<std::endian::big, uint16_t>(&datagram[0]);
        packet.format = static_cast<Format>(datagram[4] & FORMAT);
        packet.extended = (datagram[4] & EXTENDED_IDS) != 0;
        if (packet.extended)
        {
            if (datagram.size() < EXTENDED_HEADER_SIZE)
            {
                return make_unexpected(Errc::protocol_error);
            }
            packet.flag = load<std::endian::big, uint16_t>(&datagram[2]);
            packet.resent = (packet.flag & RESENT_FLAG) != 0;
            packet.block_id = load<std::endian::big, uint64_t>(&datagram[8]);
            packet.packet_id = load<std::endian::big, uint32_t>(&datagram[16]);
            packet.data = datagram.subspan(EXTENDED_HEADER_SIZE);
            return packet;
        }
        packet.resent = (packet.status & RESENT_STATUS) != 0;
        packet.block_id = load<std::endian::big, uint16_t>(&datagram[2]);
        packet.packet_id = load<std::endian::big>(datagram.subspan(5, 3));
        packet.data = datagram.subspan(LEGACY_HEADER_SIZE);
        return packet;
    }

    std::span<uint8_t const> encode(std::span<uint8_t> out, Packet const& packet)
    {
        std::size_t const size = header_size(packet.extended);
        assert(out.size() >= size);
        std::ranges::fill(out.first(size), 0);
        uint16_t status = packet.status;
        uint16_t flag = packet.flag;
        if (packet.resent and packet.extended)
        {
            flag |= RESENT_FLAG;
        }
        if (packet.resent and not packet.extended)
        {
            status |= RESENT_STATUS;
        }
        store<std::endian::big, uint16_t>(&out[0], status);
        out[4] = static_cast<uint8_t>(packet.format) & FORMAT;
        if (packet.extended)
        {
            out[4] |= EXTENDED_IDS;
            store<std::endian::big, uint16_t>(&out[2], flag);
            store<std::endian::big, uint64_t>(&out[8], packet.block_id);
            store<std::endian::big, uint32_t>(&out[16], packet.packet_id);
        }
        else
        {
            store<std::endian::big, uint16_t>(&out[2], static_cast<uint16_t>(packet.block_id));
            store<std::endian::big>(out.subspan(5, 3), packet.packet_id);
        }
        return out.first(size);
    }

    result<Leader> decode_leader(std::span<uint8_t const> data)
    {
        if (data.size() < TIMESTAMP_LEADER_SIZE)
        {
            return make_unexpected(Errc::protocol_error);
        }
        Leader leader{};
        leader.payload_type = load<std::endian::big, uint16_t>(&data[2]);
        leader.timestamp = load<std::endian::big, uint64_t>(&data[4]);
        if (base_type(leader.payload_type) == JPEG)
        {
            if (data.size() < JPEG_LEADER_SIZE)
            {
                return make_unexpected(Errc::protocol_error);
            }
            leader.jpeg_flag = data[1];
            leader.payload_data_size = load<std::endian::big, uint64_t>(&data[12]);
            leader.tick_frequency = load<std::endian::big, uint64_t>(&data[20]);
            leader.data_format = load<std::endian::big, uint32_t>(&data[28]);
            return leader;
        }
        if (base_type(leader.payload_type) != IMAGE)
        {
            return leader;
        }
        if (data.size() < IMAGE_LEADER_SIZE)
        {
            return make_unexpected(Errc::protocol_error);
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

    std::span<uint8_t const> encode_leader(std::span<uint8_t> out, Leader const& leader)
    {
        assert(out.size() >= IMAGE_LEADER_SIZE);
        std::ranges::fill(out.first(IMAGE_LEADER_SIZE), 0);
        store<std::endian::big, uint16_t>(&out[2], leader.payload_type);
        store<std::endian::big, uint64_t>(&out[4], leader.timestamp);
        if (base_type(leader.payload_type) == JPEG)
        {
            out[1] = leader.jpeg_flag;
            store<std::endian::big, uint64_t>(&out[12], leader.payload_data_size);
            store<std::endian::big, uint64_t>(&out[20], leader.tick_frequency);
            store<std::endian::big, uint32_t>(&out[28], leader.data_format);
            return out.first(JPEG_LEADER_SIZE);
        }
        store<std::endian::big, uint32_t>(&out[12], leader.pixel_format);
        store<std::endian::big, uint32_t>(&out[16], leader.width);
        store<std::endian::big, uint32_t>(&out[20], leader.height);
        store<std::endian::big, uint32_t>(&out[24], leader.offset_x);
        store<std::endian::big, uint32_t>(&out[28], leader.offset_y);
        store<std::endian::big, uint16_t>(&out[32], leader.padding_x);
        store<std::endian::big, uint16_t>(&out[34], leader.padding_y);
        return out.first(IMAGE_LEADER_SIZE);
    }

    result<Trailer> decode_trailer(std::span<uint8_t const> data)
    {
        if (data.size() < JPEG_TRAILER_SIZE)
        {
            return make_unexpected(Errc::protocol_error);
        }
        Trailer trailer{load<std::endian::big, uint16_t>(&data[2])};
        if (base_type(trailer.payload_type) == IMAGE)
        {
            if (data.size() < IMAGE_TRAILER_SIZE)
            {
                return make_unexpected(Errc::protocol_error);
            }
            trailer.height = load<std::endian::big, uint32_t>(&data[4]);
        }
        return trailer;
    }

    std::span<uint8_t const> encode_trailer(std::span<uint8_t> out, uint16_t payload_type, uint32_t height)
    {
        assert(out.size() >= IMAGE_TRAILER_SIZE);
        store<std::endian::big, uint16_t>(&out[0], 0);
        store<std::endian::big, uint16_t>(&out[2], payload_type);
        if (base_type(payload_type) == JPEG)
        {
            return out.first(JPEG_TRAILER_SIZE);
        }
        store<std::endian::big, uint32_t>(&out[4], height);
        return out.first(IMAGE_TRAILER_SIZE);
    }
}
