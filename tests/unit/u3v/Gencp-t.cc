#include <gtest/gtest.h>

#include <array>
#include <vector>

#include "kickcam/Error.h"
#include "u3v/Gencp.h"

using namespace kickcam;
using namespace kickcam::u3v;

TEST(Gencp, EncodesAReadLittleEndian)
{
    std::array<uint8_t, READ_SIZE> packet{};
    encode_read(packet, 0x0102, 0x123456789, 0x40);
    EXPECT_EQ(std::vector<uint8_t>(packet.begin(), packet.end()),
              (std::vector<uint8_t>{0x55, 0x33, 0x56, 0x43, 0x00, 0x40, 0x00, 0x08, 0x0C, 0x00, 0x02, 0x01,
                                    0x89, 0x67, 0x45, 0x23, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x00}));
}

TEST(Gencp, EncodesAWriteWhoseLengthCoversTheAddress)
{
    std::array<uint8_t, 32> packet{};
    std::vector<uint8_t> const data{0xAA, 0xBB};
    encode_write(packet, 7, 0x1C4, data);
    EXPECT_EQ(std::vector<uint8_t>(packet.begin(), packet.begin() + WRITE_HEADER_SIZE + 2),
              (std::vector<uint8_t>{0x55, 0x33, 0x56, 0x43, 0x00, 0x40, 0x02, 0x08, 0x0A, 0x00, 0x07, 0x00,
                                    0xC4, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xAA, 0xBB}));
}

TEST(Gencp, DecodesAnAck)
{
    std::vector<uint8_t> const reply{0x55, 0x33, 0x56, 0x43, 0x01, 0x00, 0x01, 0x08, 0x02, 0x00, 0x05, 0x00, 0xDE, 0xAD};
    auto ack = decode_ack(reply);
    ASSERT_TRUE(ack);
    EXPECT_EQ(ack->status, 0x0001);
    EXPECT_EQ(ack->command, 0x0801);
    EXPECT_EQ(ack->id, 5);
    EXPECT_EQ(std::vector<uint8_t>(ack->data.begin(), ack->data.end()), (std::vector<uint8_t>{0xDE, 0xAD}));
}

TEST(Gencp, RejectsAMalformedAck)
{
    std::vector<uint8_t> reply{0x55, 0x33, 0x56, 0x43, 0x00, 0x00, 0x01, 0x08, 0x02, 0x00, 0x05, 0x00, 0xDE, 0xAD};
    EXPECT_TRUE(decode_ack(reply));
    EXPECT_EQ(decode_ack(std::span{reply}.first(11)).error(), Errc::protocol_error);
    EXPECT_EQ(decode_ack(std::span{reply}.first(13)).error(), Errc::protocol_error); // shorter than its length
    reply.push_back(0);
    EXPECT_EQ(decode_ack(reply).error(), Errc::protocol_error); // longer
    reply.pop_back();
    reply[3] = 0x45; // the event prefix
    EXPECT_EQ(decode_ack(reply).error(), Errc::protocol_error);
}
