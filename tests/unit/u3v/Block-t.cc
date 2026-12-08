#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "common/helpers.h"
#include "u3v/Block.h"

using namespace kickcam;
using namespace kickcam::u3v;

namespace
{
    void put(std::vector<uint8_t>& bytes, std::size_t at, std::size_t size, uint64_t value)
    {
        for (std::size_t i = 0; i < size; ++i)
        {
            bytes[at + i] = static_cast<uint8_t>(value >> (8 * i));
        }
    }

    // USB3 Vision Table 5-7 specifies a 52-byte image leader.
    std::vector<uint8_t> leader(uint16_t type = 0x0001, std::size_t received = 52)
    {
        std::vector<uint8_t> bytes(52);
        put(bytes, 0, 4, 0x4C563355);
        put(bytes, 6, 2, 52);
        put(bytes, 8, 8, 0x0102030405060708);
        put(bytes, 18, 2, type);
        put(bytes, 20, 8, 123'456'789);
        put(bytes, 28, 4, 0x01080009);
        put(bytes, 32, 4, 640);
        put(bytes, 36, 4, 480);
        put(bytes, 40, 4, 16);
        put(bytes, 44, 4, 8);
        put(bytes, 48, 2, 4);
        bytes.resize(received);
        return bytes;
    }

    // USB3 Vision Tables 5-8 and 5-10 specify a 32-byte image trailer, or 36 with a chunk layout ID.
    std::vector<uint8_t> trailer(uint16_t status = 0, uint64_t valid = 640 * 480, std::size_t received = 32)
    {
        std::vector<uint8_t> bytes(36);
        put(bytes, 0, 4, 0x54563355);
        put(bytes, 6, 2, received);
        put(bytes, 8, 8, 0x0102030405060708);
        put(bytes, 16, 2, status);
        put(bytes, 20, 8, valid);
        put(bytes, 28, 4, 480);
        bytes.resize(received);
        return bytes;
    }

    constexpr std::size_t VALID = 640 * 480;
}

TEST(Block, AnImageBlockMakesAFrame)
{
    auto frame = check_block(leader(), trailer(), VALID);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->size, VALID);
    EXPECT_EQ(frame->block_id, 0x0102030405060708u);
    EXPECT_EQ(frame->pixel_format, 0x01080009u);
    EXPECT_EQ(frame->width, 640u);
    EXPECT_EQ(frame->height, 480u);
    EXPECT_EQ(frame->offset_x, 16u);
    EXPECT_EQ(frame->offset_y, 8u);
    EXPECT_EQ(frame->padding_x, 4u);
    EXPECT_EQ(frame->padding_y, 0u);
    EXPECT_EQ(frame->device_timestamp, 123'456'789ns);
    EXPECT_EQ(frame->capture_timestamp, steady_clock::time_point{});
    EXPECT_EQ(frame->capture_event, CaptureEvent::unknown);
}

TEST(Block, TheTrailerGivesTheHeightAndTheSize)
{
    auto bytes = trailer(0, 640 * 100);
    put(bytes, 28, 4, 100);
    auto frame = check_block(leader(), bytes, VALID);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->height, 100u);
    EXPECT_EQ(frame->size, 640u * 100);

    put(bytes, 28, 4, 481);
    EXPECT_EQ(check_block(leader(), bytes, VALID)->status, FrameStatus::aborted);
}

TEST(Block, TrailerStatusesGiveTheFrameStatus)
{
    EXPECT_EQ(check_block(leader(), trailer(0xA100, 1000), VALID)->status, FrameStatus::missing_packets);
    EXPECT_EQ(check_block(leader(), trailer(0xA100, 1000), VALID)->size, 1000u);
    EXPECT_EQ(check_block(leader(), trailer(0xA101), VALID)->status, FrameStatus::too_large);
    EXPECT_EQ(check_block(leader(), trailer(0x0001), VALID)->status, FrameStatus::complete);
    EXPECT_EQ(check_block(leader(), trailer(0x8FFF), VALID)->status, FrameStatus::aborted);
    EXPECT_EQ(check_block(leader(), trailer(0xA001), VALID)->status, FrameStatus::aborted);
}

TEST(Block, AValidSizeBeyondWhatArrivedAborts)
{
    auto frame = check_block(leader(), trailer(0, VALID), VALID - 1);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::aborted);
    EXPECT_EQ(frame->size, 0u);
    EXPECT_EQ(check_block(leader(), trailer(0, VALID - 1), VALID - 1)->status, FrameStatus::complete);
}

TEST(Block, ImageExtendedChunkCarriesTheImageFirst)
{
    auto frame = check_block(leader(0x4001), trailer(0, VALID, 36), VALID);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->size, VALID);
    EXPECT_EQ(frame->width, 640u);
    EXPECT_EQ(check_block(leader(0x4001), trailer(0, VALID, 35), VALID)->status, FrameStatus::aborted);
}

TEST(Block, OtherPayloadTypesAbortInStep)
{
    for (uint16_t type : {0x4000, 0x1001, 0x1002, 0x0002})
    {
        auto frame = check_block(leader(type), trailer(), VALID);
        ASSERT_TRUE(frame) << type;
        EXPECT_EQ(frame->status, FrameStatus::aborted);
        EXPECT_EQ(frame->size, 0u);
        EXPECT_EQ(frame->block_id, 0x0102030405060708u);
    }
}

TEST(Block, MissingMagicOrAnotherBlockIsOutOfStep)
{
    auto bad_leader = leader();
    put(bad_leader, 0, 4, 0x54563355);
    EXPECT_EQ(error_of(check_block(bad_leader, trailer(), VALID)), Errc::protocol_error);

    auto bad_trailer = trailer();
    put(bad_trailer, 0, 4, 0x4C563355);
    EXPECT_EQ(error_of(check_block(leader(), bad_trailer, VALID)), Errc::protocol_error);

    auto other = trailer();
    put(other, 8, 8, 0x0102030405060709);
    EXPECT_EQ(error_of(check_block(leader(), other, VALID)), Errc::protocol_error);
}

TEST(Block, TruncationAtEachSizeBoundary)
{
    EXPECT_EQ(error_of(check_block(leader(0x0001, 19), trailer(), VALID)), Errc::protocol_error);
    EXPECT_EQ(error_of(check_block({}, trailer(), VALID)), Errc::protocol_error);
    EXPECT_EQ(check_block(leader(0x0001, 20), trailer(), VALID)->status, FrameStatus::aborted);
    EXPECT_EQ(check_block(leader(0x0001, 51), trailer(), VALID)->status, FrameStatus::aborted);
    EXPECT_EQ(error_of(check_block(leader(), trailer(0, VALID, 27), VALID)), Errc::protocol_error);
    EXPECT_EQ(check_block(leader(), trailer(0, VALID, 28), VALID)->status, FrameStatus::aborted);
    EXPECT_EQ(check_block(leader(), trailer(0, VALID, 31), VALID)->status, FrameStatus::aborted);
}

TEST(Block, DeclaredSizesLieBetweenTheMinimumAndWhatArrived)
{
    auto small = leader();
    put(small, 6, 2, 51);
    EXPECT_EQ(check_block(small, trailer(), VALID)->status, FrameStatus::aborted);

    auto large = leader();
    put(large, 6, 2, 53);
    EXPECT_EQ(check_block(large, trailer(), VALID)->status, FrameStatus::aborted);

    auto appended = leader(0x0001, 64);
    put(appended, 6, 2, 60);
    EXPECT_EQ(check_block(appended, trailer(), VALID)->status, FrameStatus::complete);

    auto short_trailer = trailer();
    put(short_trailer, 6, 2, 31);
    EXPECT_EQ(check_block(leader(), short_trailer, VALID)->status, FrameStatus::aborted);
}
