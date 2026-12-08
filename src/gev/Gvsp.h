#ifndef KICKCAM_GEV_GVSP_H
#define KICKCAM_GEV_GVSP_H

#include <cstddef>
#include <cstdint>
#include <span>

#include "kickcam/Error.h"

namespace kickcam::gev::gvsp
{
    constexpr std::size_t LEGACY_HEADER_SIZE = 8;   // 16-bit block id, 24-bit packet id
    constexpr std::size_t EXTENDED_HEADER_SIZE = 20; // 64-bit block id, 32-bit packet id
    constexpr std::size_t IP_UDP_HEADERS = 28;
    constexpr std::size_t IMAGE_LEADER_SIZE = 36;
    constexpr std::size_t IMAGE_TRAILER_SIZE = 8;
    constexpr std::size_t JPEG_LEADER_SIZE = 32;
    constexpr std::size_t JPEG_TRAILER_SIZE = 4;

    // IPv4 hosts must accept 576-byte datagrams (RFC 791, section 3.1).
    constexpr uint16_t MIN_PACKET_SIZE = 576;

    constexpr uint16_t ERROR_STATUS = 0x8000;

    // The device no longer holds the requested data (GigE Vision 2.2, table 16-2).
    constexpr uint16_t PACKET_UNAVAILABLE = 0x800C;
    constexpr uint16_t PACKET_AND_PREVIOUS_REMOVED_FROM_MEMORY = 0x8011;
    constexpr uint16_t PACKET_REMOVED_FROM_MEMORY = 0x8012;

    // The requested data may still become available (GigE Vision 2.2, table 16-2).
    constexpr uint16_t PACKET_NOT_YET_AVAILABLE = 0x8010;
    constexpr uint16_t PACKET_TEMPORARILY_UNAVAILABLE = 0x8014;

    constexpr uint16_t IMAGE = 0x0001;
    constexpr uint16_t JPEG = 0x0006;

    // Drops the extended chunk bit only: a device-specific type (bit 15) matches no standard type.
    constexpr uint16_t base_type(uint16_t payload_type)
    {
        return payload_type & 0xBFFF;
    }

    // A JPEG leader carries a JPEG 2000 colour space in data_format (GigE Vision 2.2, 25.7.3).
    constexpr uint8_t JPEG_ENUMCS = 0x01;
    constexpr uint32_t ENUMCS_GREYSCALE = 17;
    constexpr uint32_t ENUMCS_SYCC = 18;

    // A resent packet uses the status with legacy IDs or the flag with extended IDs (GigE Vision 2.2, figure 24-3).
    constexpr uint16_t RESENT_STATUS = 0x0100;
    constexpr uint16_t RESENT_FLAG = 0x0001;

    enum class Format : uint8_t
    {
        leader = 1,
        trailer = 2,
        payload = 3,
    };

    constexpr std::size_t header_size(bool extended)
    {
        if (extended)
        {
            return EXTENDED_HEADER_SIZE;
        }
        return LEGACY_HEADER_SIZE;
    }

    // Payload bytes a packet of packet_size carries, IP and UDP headers included in the size.
    constexpr std::size_t data_per_packet(std::size_t packet_size, bool extended)
    {
        return packet_size - IP_UDP_HEADERS - header_size(extended);
    }

    constexpr uint32_t trailer_id(std::size_t payload_size, std::size_t data_per_packet)
    {
        return static_cast<uint32_t>((payload_size + data_per_packet - 1) / data_per_packet) + 1;
    }

    struct Packet
    {
        uint16_t status;
        uint16_t flag; // extended ids only
        uint64_t block_id;
        uint32_t packet_id;
        Format format; // may hold a format KickCam does not handle
        bool extended;
        bool resent; // encoded in the status or the flag
        std::span<uint8_t const> data;
    };

    // protocol_error when the datagram is shorter than its header.
    result<Packet> decode(std::span<uint8_t const> datagram);

    std::span<uint8_t const> encode(std::span<uint8_t> out, Packet const& packet);

    struct Leader
    {
        uint16_t payload_type;
        uint64_t timestamp;
        uint32_t pixel_format;
        uint32_t width;
        uint32_t height;
        uint32_t offset_x;
        uint32_t offset_y;
        uint16_t padding_x;
        uint16_t padding_y;
        uint64_t payload_data_size{0}; // JPEG fields from here
        uint64_t tick_frequency{0};
        uint32_t data_format{0};
        uint8_t jpeg_flag{0};
    };

    // Reads an image or a JPEG leader; other payload types fill payload_type and timestamp only.
    result<Leader> decode_leader(std::span<uint8_t const> data);

    std::span<uint8_t const> encode_leader(std::span<uint8_t> out, Leader const& leader);

    struct Trailer
    {
        uint16_t payload_type;
        uint32_t height{0}; // image trailers only: the actual height, below the leader's for variable-height sources
    };

    // protocol_error when shorter than the trailer of its payload type.
    result<Trailer> decode_trailer(std::span<uint8_t const> data);

    // A GVSP JPEG trailer omits the image height.
    std::span<uint8_t const> encode_trailer(std::span<uint8_t> out, uint16_t payload_type, uint32_t height);
}

#endif
