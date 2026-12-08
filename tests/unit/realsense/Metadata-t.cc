#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include <vector>

#include "kickcam/bytes.h"
#include "realsense/Metadata.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::realsense;
using testing::ElementsAre;

namespace
{
    // A uvc_meta_buf: system timestamp, SOF, then a payload header with PTS and SCR followed by blocks.
    class Buffer
    {
    public:
        Buffer()
            : bytes_(22, 0xAA)
        {
            store<std::endian::little>(&bytes_[0], uint64_t{123456789});
            store<std::endian::little>(&bytes_[8], uint16_t{0x0578});
            bytes_[11] = 0x8E; // EOH, SCR, PTS, EOF; the length at 10 is set by bytes()
            store<std::endian::little>(&bytes_[12], uint32_t{37218690});
        }

        Buffer& block(uint32_t id, uint32_t version, uint32_t flags, std::vector<uint32_t> const& fields)
        {
            u32(id);
            u32(static_cast<uint32_t>(16 + 4 * fields.size()));
            u32(version);
            u32(flags);
            for (uint32_t field : fields)
            {
                u32(field);
            }
            return *this;
        }

        Buffer& raw(std::vector<uint8_t> const& bytes)
        {
            bytes_.insert(bytes_.end(), bytes.begin(), bytes.end());
            return *this;
        }

        std::vector<uint8_t> bytes() const
        {
            std::vector<uint8_t> done = bytes_;
            done[10] = static_cast<uint8_t>(done.size() - 10);
            return done;
        }

    private:
        void u32(uint32_t value)
        {
            bytes_.resize(bytes_.size() + 4);
            store<std::endian::little>(&bytes_[bytes_.size() - 4], value);
        }

        std::vector<uint8_t> bytes_;
    };

    constexpr uint32_t DEPTH = 0x80000000;
    constexpr uint32_t TIMING = 0x80000001;
    constexpr uint32_t CONFIGURATION = 0x80000002;

    // Depth Control v3: emitter mode 1 and LED power 0x0203 pack into the last u32.
    std::vector<uint32_t> const DEPTH_V3{29, 9947, 150, 1, 1, 32, 224, 18, 126, 0, 0x02030001};
}

TEST(RealSenseMetadata, D455DepthBlocks)
{
    Buffer buffer;
    buffer.block(TIMING, 1, 0x3F, {7, 4973, 8000, 9947, 11111, 0});
    buffer.block(3, 1, 0, std::vector<uint32_t>(16));
    buffer.block(DEPTH, 3, 0xFF, DEPTH_V3);
    buffer.block(CONFIGURATION, 3, 0x7FB, {0x00003E00, 0x00010000, 0x00900100, 0x0000005A, 0x00000002, 0});
    buffer.raw(std::vector<uint8_t>(16));
    auto metadata = parse_metadata(buffer.bytes());
    ASSERT_TRUE(metadata) << metadata.error().message();
    EXPECT_EQ(metadata->system_timestamp, nanoseconds{123456789});
    EXPECT_EQ(metadata->pts_us, 37218690u);
    EXPECT_EQ(metadata->timing.flags, 0x3Fu);
    EXPECT_EQ(metadata->timing.frame_counter, 7u);
    EXPECT_EQ(metadata->timing.frame_interval_us, 11111u);
    EXPECT_EQ(metadata->depth.flags, 0xFFu);
    EXPECT_EQ(metadata->depth.gain, 29u);
    EXPECT_EQ(metadata->depth.laser_power, 150u);
    EXPECT_THAT(metadata->depth.ae_roi, ElementsAre(32u, 224u, 18u, 126u));
    EXPECT_EQ(metadata->depth.emitter_mode, 1);
    EXPECT_EQ(metadata->depth.led_power, 0x0203);
    EXPECT_EQ(metadata->configuration.flags, 0x7FBu);
    EXPECT_EQ(metadata->configuration.sku, 0x3E);
    EXPECT_EQ(metadata->configuration.format, 1);
    EXPECT_EQ(metadata->configuration.width, 256);
    EXPECT_EQ(metadata->configuration.height, 144);
    EXPECT_EQ(metadata->configuration.fps, 90);
    EXPECT_EQ(metadata->configuration.trigger, 0);
    EXPECT_EQ(metadata->configuration.calibration_count, 2);
}

TEST(RealSenseMetadata, Version1BlocksLeaveTheirLaterFieldsInvalid)
{
    Buffer buffer;
    buffer.block(DEPTH, 1, 0x1FF, DEPTH_V3);
    buffer.block(CONFIGURATION, 1, 0x1FF, {0, 0, 0, 0, 0});
    auto metadata = parse_metadata(buffer.bytes());
    ASSERT_TRUE(metadata);
    EXPECT_EQ(metadata->depth.flags, 0x7Fu);
    EXPECT_EQ(metadata->depth.emitter_mode, 0);
    EXPECT_EQ(metadata->configuration.flags, 0xFFu);
    EXPECT_EQ(metadata->timing.flags, 0u);
}

TEST(RealSenseMetadata, UnknownAndTruncatedBlocks)
{
    Buffer buffer;
    buffer.block(0x80000005, 1, 0xFFFF, {1, 2, 3}).block(TIMING, 1, 0x3F, {5, 0, 0, 0, 0, 0});
    buffer.raw({0x00, 0x00, 0x00, 0x80, 0xFF, 0x00, 0x00, 0x00});
    auto metadata = parse_metadata(buffer.bytes());
    ASSERT_TRUE(metadata);
    EXPECT_EQ(metadata->timing.frame_counter, 5u);
    EXPECT_EQ(metadata->depth.flags, 0u);

    std::vector<uint8_t> const short_timing = Buffer{}.block(TIMING, 1, 0x3F, {5, 0}).bytes();
    EXPECT_EQ(parse_metadata(short_timing).value().timing.flags, 0u);
}

TEST(RealSenseMetadata, MalformedBuffersFail)
{
    std::vector<uint8_t> bytes = Buffer{}.block(TIMING, 1, 0x3F, {5, 0, 0, 0, 0, 0}).bytes();
    EXPECT_EQ(error_of(parse_metadata(std::span{bytes}.first(bytes.size() - 1))), Errc::protocol_error);
    EXPECT_EQ(error_of(parse_metadata(std::span{bytes}.first(11))), Errc::protocol_error);
    bytes[11] = 0x80;
    EXPECT_EQ(error_of(parse_metadata(bytes)), Errc::protocol_error);

    std::vector<uint8_t> scr_missing = Buffer{}.bytes();
    scr_missing.resize(16);
    scr_missing[10] = 6;
    EXPECT_EQ(error_of(parse_metadata(scr_missing)), Errc::protocol_error);
    scr_missing[11] = 0x84;
    EXPECT_TRUE(parse_metadata(scr_missing));
}

TEST(RealSenseMetadata, LongestHeader)
{
    Buffer buffer;
    buffer.raw(std::vector<uint8_t>(255 - 12));
    std::vector<uint8_t> const bytes = buffer.bytes();
    ASSERT_EQ(bytes[10], 255);
    EXPECT_TRUE(parse_metadata(bytes));
}

TEST(RealSenseMetadata, PtsWidensAcrossItsWrap)
{
    uint64_t pts = widened_pts(0, 0xFFFFFF00);
    EXPECT_EQ(pts, 0xFFFFFF00u);
    pts = widened_pts(pts, 0x00000100);
    EXPECT_EQ(pts, 0x100000100u);
    pts = widened_pts(pts, 0x00002000);
    EXPECT_EQ(pts, 0x100002000u);
}

namespace
{
    Metadata with_pts(uint32_t pts)
    {
        Metadata metadata{};
        metadata.pts_us = pts;
        return metadata;
    }

    Frame frame_of(uint64_t block_id)
    {
        Frame frame{};
        frame.block_id = block_id;
        frame.device_timestamp = nanoseconds{7};
        frame.capture_timestamp = steady_clock::time_point{5s};
        frame.capture_event = CaptureEvent::start_of_exposure;
        return frame;
    }
}

TEST(RealSenseMetadataPairing, FramesTakeTheirOwnMetadataAndDeviceClock)
{
    Pairing pairing;
    for (uint32_t sequence = 0; sequence < 9; ++sequence)
    {
        pairing.receive(sequence, with_pts(1000 + sequence));
        Frame frame = frame_of(sequence + 1);
        pairing.deliver(frame);
        EXPECT_EQ(frame.device_timestamp, microseconds{1000 + sequence});
        EXPECT_EQ(frame.capture_timestamp, steady_clock::time_point{5s});
        EXPECT_EQ(frame.capture_event, CaptureEvent::start_of_exposure);
    }
    // IDs 1 and 9 collide modulo 8. History is ordered by arrival.
    EXPECT_EQ(error_of(pairing.metadata(1)), Errc::not_available);
    for (uint64_t block = 2; block <= 9; ++block)
    {
        auto metadata = pairing.metadata(block);
        ASSERT_TRUE(metadata) << block;
        EXPECT_EQ(metadata->block_id, block);
        EXPECT_EQ(metadata->pts_us, 1000 + block - 1);
    }
}

TEST(RealSenseMetadataPairing, MetadataAheadOfItsFrameWaits)
{
    Pairing pairing;
    for (uint32_t sequence = 0; sequence < 8; ++sequence)
    {
        pairing.receive(sequence, with_pts(100 + sequence));
    }
    for (uint64_t block = 1; block <= 8; ++block)
    {
        Frame frame = frame_of(block);
        pairing.deliver(frame);
        EXPECT_EQ(frame.device_timestamp, microseconds{100 + block - 1});
    }
}

TEST(RealSenseMetadataPairing, AFrameWithoutMetadataHasNoDeviceTime)
{
    Pairing pairing;
    pairing.receive(0, with_pts(500));
    Frame first = frame_of(1);
    pairing.deliver(first);
    Frame second = frame_of(2);
    pairing.deliver(second);
    EXPECT_EQ(second.device_timestamp, 0ns);
    EXPECT_EQ(second.capture_timestamp, steady_clock::time_point{5s});
    EXPECT_EQ(second.capture_event, CaptureEvent::start_of_exposure);
    EXPECT_EQ(error_of(pairing.metadata(2)), Errc::not_available);
    EXPECT_TRUE(pairing.metadata(1));
}

TEST(RealSenseMetadataPairing, TheNewestOfASequenceWinsAndOlderOnesGo)
{
    Pairing pairing;
    pairing.receive(0, with_pts(10));
    pairing.receive(0, with_pts(20));
    pairing.receive(1, with_pts(30));
    Frame frame = frame_of(1);
    pairing.deliver(frame);
    EXPECT_EQ(frame.device_timestamp, microseconds{20});
}

TEST(RealSenseMetadataPairing, ANewAcquisitionForgetsTheLastOne)
{
    Pairing pairing;
    pairing.receive(0, with_pts(10));
    Frame old = frame_of(1);
    pairing.deliver(old);
    pairing.receive(1, with_pts(20)); // its frame never came
    pairing.clear();
    EXPECT_EQ(error_of(pairing.metadata(1)), Errc::not_available);
    Frame restarted = frame_of(2);
    pairing.deliver(restarted);
    EXPECT_EQ(restarted.device_timestamp, 0ns);
}
