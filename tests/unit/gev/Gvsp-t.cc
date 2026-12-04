#include <gtest/gtest.h>

#include <array>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/PixelFormat.h"
#include "gev/Gvsp.h"

using namespace kickcam::gev;

TEST(Gvsp, DecodesALegacyHeader)
{
    std::vector<uint8_t> const datagram{0x00, 0x00, 0x12, 0x34, 0x03, 0x01, 0x02, 0x03, 0xAA, 0xBB};
    auto packet = gvsp::decode(datagram);
    ASSERT_TRUE(packet);
    EXPECT_FALSE(packet->extended);
    EXPECT_EQ(packet->block_id, 0x1234u);
    EXPECT_EQ(packet->packet_id, 0x010203u);
    EXPECT_EQ(packet->format, gvsp::Format::payload);
    EXPECT_EQ(packet->data.size(), 2u);
}

TEST(Gvsp, DecodesAnExtendedHeader)
{
    std::vector<uint8_t> datagram(22);
    datagram[0] = 0x80;
    datagram[1] = 0x0C;
    datagram[4] = 0x81;
    datagram[8] = 0x01;
    datagram[15] = 0x02;
    datagram[16] = 0x10;
    auto packet = gvsp::decode(datagram);
    ASSERT_TRUE(packet);
    EXPECT_TRUE(packet->extended);
    EXPECT_EQ(packet->status, 0x800Cu);
    EXPECT_EQ(packet->block_id, 0x0100000000000002u);
    EXPECT_EQ(packet->packet_id, 0x10000000u);
    EXPECT_EQ(packet->format, gvsp::Format::leader);
    EXPECT_EQ(packet->data.size(), 2u);
}

TEST(Gvsp, RejectsATruncatedHeader)
{
    EXPECT_EQ(gvsp::decode(std::vector<uint8_t>(7)).error(), kickcam::Errc::protocol_error);
    std::vector<uint8_t> extended(19);
    extended[4] = 0x81;
    EXPECT_EQ(gvsp::decode(extended).error(), kickcam::Errc::protocol_error);
}

TEST(Gvsp, DecodesAnImageLeader)
{
    std::vector<uint8_t> data(36);
    data[3] = 0x01;              // image
    data[11] = 0x2A;             // timestamp 42
    data[12] = 0x01;             // pixel format 0x01080001
    data[13] = 0x08;
    data[15] = 0x01;
    data[18] = 0x05;             // width 1280
    data[22] = 0x04;             // height 1024
    data[33] = 0x02;             // padding x 2
    auto leader = gvsp::decode_leader(data);
    ASSERT_TRUE(leader);
    EXPECT_EQ(leader->payload_type, gvsp::IMAGE);
    EXPECT_EQ(leader->timestamp, 42u);
    EXPECT_EQ(leader->pixel_format, kickcam::pfnc::Mono8);
    EXPECT_EQ(leader->width, 1280u);
    EXPECT_EQ(leader->height, 1024u);
    EXPECT_EQ(leader->padding_x, 2u);
    EXPECT_EQ(gvsp::decode_leader(std::span{data}.first(20)).error(), kickcam::Errc::protocol_error);
    EXPECT_EQ(gvsp::decode_leader(std::span{data}.first(11)).error(), kickcam::Errc::protocol_error);
}

TEST(Gvsp, EncodesALegacyHeader)
{
    std::array<uint8_t, gvsp::EXTENDED_HEADER_SIZE> out{};
    gvsp::Packet const packet{
        .status = gvsp::RESENT_STATUS,
        .flag = 0,
        .block_id = 0xFFFF,
        .packet_id = 0x123456,
        .format = gvsp::Format::trailer,
        .extended = false,
        .data = {},
    };
    auto const header = gvsp::encode(out, packet);
    EXPECT_EQ(std::vector<uint8_t>(header.begin(), header.end()), (std::vector<uint8_t>{0x01, 0x00, 0xFF, 0xFF, 0x02, 0x12, 0x34, 0x56}));
    auto decoded = gvsp::decode(header);
    ASSERT_TRUE(decoded);
    EXPECT_EQ(decoded->status, packet.status);
    EXPECT_EQ(decoded->block_id, packet.block_id);
    EXPECT_EQ(decoded->packet_id, packet.packet_id);
    EXPECT_EQ(decoded->format, packet.format);
    EXPECT_FALSE(decoded->extended);
    EXPECT_TRUE(decoded->data.empty());
}

TEST(Gvsp, EncodesAnExtendedHeader)
{
    std::array<uint8_t, gvsp::EXTENDED_HEADER_SIZE> out;
    out.fill(0xAA);
    gvsp::Packet const packet{
        .status = gvsp::PACKET_UNAVAILABLE,
        .flag = gvsp::RESENT_FLAG,
        .block_id = 0x0102030405060708,
        .packet_id = 0x89ABCDEF,
        .format = gvsp::Format::leader,
        .extended = true,
        .data = {},
    };
    auto const header = gvsp::encode(out, packet);
    ASSERT_EQ(header.size(), gvsp::EXTENDED_HEADER_SIZE);
    EXPECT_EQ(header[4], 0x81);
    EXPECT_EQ(header[5], 0x00); // reserved
    auto decoded = gvsp::decode(header);
    ASSERT_TRUE(decoded);
    EXPECT_EQ(decoded->status, packet.status);
    EXPECT_EQ(decoded->flag, packet.flag);
    EXPECT_EQ(decoded->block_id, packet.block_id);
    EXPECT_EQ(decoded->packet_id, packet.packet_id);
    EXPECT_EQ(decoded->format, packet.format);
    EXPECT_TRUE(decoded->extended);
}

TEST(Gvsp, EncodesAnImageLeader)
{
    gvsp::Leader const leader{
        .payload_type = gvsp::IMAGE,
        .timestamp = 0x0102030405060708,
        .pixel_format = kickcam::pfnc::Mono8,
        .width = 1280,
        .height = 1024,
        .offset_x = 16,
        .offset_y = 8,
        .padding_x = 2,
        .padding_y = 4,
    };
    std::array<uint8_t, gvsp::IMAGE_LEADER_SIZE> out;
    out.fill(0xAA);
    auto const data = gvsp::encode_leader(out, leader);
    ASSERT_EQ(data.size(), gvsp::IMAGE_LEADER_SIZE);
    EXPECT_EQ(data[0], 0x00); // field information
    EXPECT_EQ(data[1], 0x00);
    auto decoded = gvsp::decode_leader(data);
    ASSERT_TRUE(decoded);
    EXPECT_EQ(decoded->payload_type, leader.payload_type);
    EXPECT_EQ(decoded->timestamp, leader.timestamp);
    EXPECT_EQ(decoded->pixel_format, leader.pixel_format);
    EXPECT_EQ(decoded->width, leader.width);
    EXPECT_EQ(decoded->height, leader.height);
    EXPECT_EQ(decoded->offset_x, leader.offset_x);
    EXPECT_EQ(decoded->offset_y, leader.offset_y);
    EXPECT_EQ(decoded->padding_x, leader.padding_x);
    EXPECT_EQ(decoded->padding_y, leader.padding_y);
}

TEST(Gvsp, EncodesAnImageTrailer)
{
    std::array<uint8_t, gvsp::IMAGE_TRAILER_SIZE> out;
    out.fill(0xAA);
    auto const data = gvsp::encode_trailer(out, gvsp::IMAGE, 1024);
    EXPECT_EQ(std::vector<uint8_t>(data.begin(), data.end()), (std::vector<uint8_t>{0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x04, 0x00}));
}

TEST(Gvsp, PacketGeometry)
{
    EXPECT_EQ(gvsp::header_size(false), 8u);
    EXPECT_EQ(gvsp::header_size(true), 20u);
    EXPECT_EQ(gvsp::data_per_packet(1500, false), 1464u);
    EXPECT_EQ(gvsp::data_per_packet(1500, true), 1452u);
    EXPECT_EQ(gvsp::trailer_id(1464 * 3, 1464), 4u);
    EXPECT_EQ(gvsp::trailer_id(1464 * 3 + 1, 1464), 5u);
    EXPECT_EQ(gvsp::trailer_id(0, 1464), 1u);
}
