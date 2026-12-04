#include <gtest/gtest.h>

#include <vector>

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
    EXPECT_FALSE(gvsp::decode(std::vector<uint8_t>(7)));
    std::vector<uint8_t> extended(19);
    extended[4] = 0x81;
    EXPECT_FALSE(gvsp::decode(extended));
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
    EXPECT_EQ(leader->pixel_format, 0x01080001u);
    EXPECT_EQ(leader->width, 1280u);
    EXPECT_EQ(leader->height, 1024u);
    EXPECT_EQ(leader->padding_x, 2u);
    EXPECT_FALSE(gvsp::decode_leader(std::span{data}.first(20)));
}
