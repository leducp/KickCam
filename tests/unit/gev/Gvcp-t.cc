#include <gtest/gtest.h>

#include <vector>

#include "kickcam/Error.h"
#include "kickcam/bytes.h"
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
    EXPECT_EQ(gvcp::decode(std::vector<uint8_t>{0x00, 0x00, 0x00, 0x81, 0x00}).error(), kickcam::Errc::protocol_error);
    EXPECT_EQ(gvcp::decode(std::vector<uint8_t>{0x00, 0x00, 0x00, 0x81, 0x00, 0x04, 0x00, 0x01, 0x00, 0x00}).error(),
              kickcam::Errc::protocol_error);
}

TEST(Gvcp, MapsDeviceStatus)
{
    EXPECT_EQ(gvcp::status_error(0x8001), kickcam::Errc::not_implemented);
    EXPECT_EQ(gvcp::status_error(0x8003), kickcam::Errc::invalid_address);
    EXPECT_EQ(gvcp::status_error(0x8006), kickcam::Errc::access_denied);
    EXPECT_EQ(gvcp::status_error(0x8007), kickcam::Errc::busy);
    EXPECT_EQ(gvcp::status_error(0x8FFF), kickcam::Errc::device_error);
}

TEST(Gvcp, EncodesAnAckThatDecodes)
{
    gvcp::Packet packet;
    std::vector<uint8_t> const payload{0x00, 0x00, 0x00, 0x02};
    auto bytes = gvcp::encode_ack(packet, gvcp::status::WRITE_PROTECT, gvcp::Command::write_reg_ack, 0x1234, payload);
    EXPECT_EQ(std::vector<uint8_t>(bytes.begin(), bytes.end()),
              (std::vector<uint8_t>{0x80, 0x04, 0x00, 0x83, 0x00, 0x04, 0x12, 0x34, 0x00, 0x00, 0x00, 0x02}));

    auto ack = gvcp::decode(bytes);
    ASSERT_TRUE(ack);
    EXPECT_EQ(ack->status, gvcp::status::WRITE_PROTECT);
    EXPECT_EQ(ack->answer, gvcp::Command::write_reg_ack);
    EXPECT_EQ(ack->id, 0x1234);
    EXPECT_EQ(std::vector<uint8_t>(ack->payload.begin(), ack->payload.end()), payload);
}

TEST(Gvcp, MapsErrorsBackToStatus)
{
    for (uint16_t status : {0x8001, 0x8002, 0x8003, 0x8004, 0x8005, 0x8006, 0x8007})
    {
        EXPECT_EQ(gvcp::status_of(gvcp::status_error(status)), status);
    }
    EXPECT_EQ(gvcp::status_of(kickcam::Errc::device_error), gvcp::status::ERROR);
    EXPECT_EQ(gvcp::status_of(kickcam::Errc::timeout), gvcp::status::ERROR);
    EXPECT_EQ(gvcp::status_of(std::make_error_code(std::errc::invalid_argument)), gvcp::status::ERROR);
}

TEST(Gvcp, DecodesACommand)
{
    std::vector<uint8_t> const datagram{0x42, 0x11, 0x00, 0x82, 0x00, 0x08, 0x00, 0x09, 0x00, 0x00, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x01};
    auto command = gvcp::decode_command(datagram);
    ASSERT_TRUE(command);
    EXPECT_EQ(command->flags, 0x11);
    EXPECT_EQ(command->command, gvcp::Command::write_reg);
    EXPECT_EQ(command->length, 8);
    EXPECT_EQ(command->id, 9);
    EXPECT_EQ(command->payload.size(), 8u);

    // A payload shorter than the header says is kept as it is.
    auto truncated = gvcp::decode_command(std::span{datagram}.first(12));
    ASSERT_TRUE(truncated);
    EXPECT_EQ(truncated->length, 8);
    EXPECT_EQ(truncated->payload.size(), 4u);
}

TEST(Gvcp, RejectsWhatIsNotACommand)
{
    EXPECT_EQ(gvcp::decode_command(std::vector<uint8_t>{0x42, 0x01, 0x00, 0x80, 0x00, 0x00, 0x00}).error(), kickcam::Errc::protocol_error);
    EXPECT_EQ(gvcp::decode_command(std::vector<uint8_t>{0x43, 0x01, 0x00, 0x80, 0x00, 0x00, 0x00, 0x01}).error(), kickcam::Errc::protocol_error);
}

TEST(Gvcp, EncodesALegacyResend)
{
    gvcp::Packet packet;
    auto bytes = gvcp::encode_resend(packet, 0x0102, {.block_id = 0x1234, .first = 3, .last = 0xFFFFFFFF, .extended = false});
    EXPECT_EQ(std::vector<uint8_t>(bytes.begin(), bytes.end()),
              (std::vector<uint8_t>{0x42, 0x00, 0x00, 0x40, 0x00, 0x0C, 0x01, 0x02,
                                    0x00, 0x00, 0x12, 0x34, 0x00, 0x00, 0x00, 0x03, 0xFF, 0xFF, 0xFF, 0xFF}));
}

TEST(Gvcp, EncodesAnExtendedResend)
{
    gvcp::Packet packet;
    auto bytes = gvcp::encode_resend(packet, 7, {.block_id = 0x0102030405060708, .first = 1, .last = 2, .extended = true});
    EXPECT_EQ(std::vector<uint8_t>(bytes.begin(), bytes.end()),
              (std::vector<uint8_t>{0x42, 0x10, 0x00, 0x40, 0x00, 0x14, 0x00, 0x07,
                                    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x02,
                                    0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08}));
}

TEST(Gvcp, DecodesAResend)
{
    std::vector<uint8_t> const legacy{0x42, 0x00, 0x00, 0x40, 0x00, 0x0C, 0x00, 0x01,
                                      0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x04};
    auto resend = gvcp::decode_resend(*gvcp::decode_command(legacy));
    ASSERT_TRUE(resend);
    EXPECT_EQ(resend->block_id, 5u);
    EXPECT_EQ(resend->first, 2u);
    EXPECT_EQ(resend->last, 4u);
    EXPECT_FALSE(resend->extended);

    std::vector<uint8_t> const extended{0x42, 0x10, 0x00, 0x40, 0x00, 0x14, 0x00, 0x01,
                                        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
                                        0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x09};
    resend = gvcp::decode_resend(*gvcp::decode_command(extended));
    ASSERT_TRUE(resend);
    EXPECT_EQ(resend->block_id, 0x0000010000000009u);
    EXPECT_EQ(resend->first, 0u);
    EXPECT_EQ(resend->last, gvcp::UP_TO_TRAILER);
    EXPECT_TRUE(resend->extended);
}

TEST(Gvcp, RejectsAMalformedResend)
{
    // Extended ids with a legacy payload.
    std::vector<uint8_t> const short_payload{0x42, 0x10, 0x00, 0x40, 0x00, 0x0C, 0x00, 0x01,
                                             0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x04};
    EXPECT_EQ(gvcp::decode_resend(*gvcp::decode_command(short_payload)).error(), kickcam::Errc::protocol_error);

    std::vector<uint8_t> const channel_1{0x42, 0x00, 0x00, 0x40, 0x00, 0x0C, 0x00, 0x01,
                                         0x00, 0x01, 0x00, 0x05, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x04};
    EXPECT_EQ(gvcp::decode_resend(*gvcp::decode_command(channel_1)).error(), kickcam::Errc::invalid_parameter);
}
