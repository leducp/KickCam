#include <gtest/gtest.h>

#include <vector>

#include "kickcam/Error.h"
#include "gev/Gvcp.h"

using namespace kickcam::gev;

TEST(Gvcp, EncodesTheHeaderBigEndian)
{
    gvcp::Packet packet;
    std::vector<uint8_t> const payload{0x00, 0x00, 0x0A, 0x00};
    auto bytes = gvcp::encode(packet, gvcp::ACK_REQUIRED, gvcp::Command::read_reg, 0x1234, payload);
    EXPECT_EQ(std::vector<uint8_t>(bytes.begin(), bytes.end()),
              (std::vector<uint8_t>{0x42, 0x01, 0x00, 0x80, 0x00, 0x04, 0x12, 0x34, 0x00, 0x00, 0x0A, 0x00}));
}

TEST(Gvcp, DecodesAnAck)
{
    std::vector<uint8_t> const datagram{0x80, 0x06, 0x00, 0x83, 0x00, 0x04, 0x00, 0x07, 0x00, 0x00, 0x00, 0x01, 0xEE};
    auto ack = gvcp::decode(datagram);
    ASSERT_TRUE(ack);
    EXPECT_EQ(ack->status, 0x8006);
    EXPECT_EQ(ack->answer, gvcp::Command::write_reg_ack);
    EXPECT_EQ(ack->id, 7);
    EXPECT_EQ(std::vector<uint8_t>(ack->payload.begin(), ack->payload.end()), (std::vector<uint8_t>{0x00, 0x00, 0x00, 0x01}));
}

TEST(Gvcp, RejectsATruncatedAck)
{
    EXPECT_FALSE(gvcp::decode(std::vector<uint8_t>{0x00, 0x00, 0x00, 0x81, 0x00}));
    EXPECT_FALSE(gvcp::decode(std::vector<uint8_t>{0x00, 0x00, 0x00, 0x81, 0x00, 0x04, 0x00, 0x01, 0x00, 0x00}));
}

TEST(Gvcp, LoadsAndStoresBigEndian)
{
    std::array<uint8_t, 4> bytes{};
    gvcp::store32(bytes.data(), 0x01020304);
    EXPECT_EQ(bytes, (std::array<uint8_t, 4>{1, 2, 3, 4}));
    EXPECT_EQ(gvcp::load32(bytes.data()), 0x01020304u);
    gvcp::store16(bytes.data(), 0xA0B0);
    EXPECT_EQ(gvcp::load16(bytes.data()), 0xA0B0);
}

TEST(Gvcp, MapsDeviceStatus)
{
    EXPECT_EQ(gvcp::status_error(0x8001), kickcam::Errc::not_implemented);
    EXPECT_EQ(gvcp::status_error(0x8003), kickcam::Errc::invalid_address);
    EXPECT_EQ(gvcp::status_error(0x8006), kickcam::Errc::access_denied);
    EXPECT_EQ(gvcp::status_error(0x8007), kickcam::Errc::busy);
    EXPECT_EQ(gvcp::status_error(0x8FFF), kickcam::Errc::device_error);
}
