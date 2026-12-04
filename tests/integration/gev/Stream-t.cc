#include <gtest/gtest.h>

#include <algorithm>
#include <thread>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Device.h"
#include "kickcam/gev/Network.h"
#include "kickcam/gev/Stream.h"
#include "gev/Bootstrap.h"
#include "FakeDevice.h"

using namespace kickcam;
using namespace kickcam::gev;

namespace
{
    class StreamTest : public testing::Test
    {
    protected:
        void SetUp() override
        {
            auto opened = Device::open(fake.endpoint(), {.timeout = 50ms, .retries = 2});
            ASSERT_TRUE(opened) << opened.error().message();
            device = std::move(*opened);
            ASSERT_TRUE(device->take_control(false));
        }

        uint16_t host_port() const
        {
            return static_cast<uint16_t>(fake.load32(bootstrap::SCP) & 0xFFFF);
        }

        FakeDevice fake;
        std::unique_ptr<Device> device;
    };
}

TEST_F(StreamTest, OpensTheChannelTowardsTheHost)
{
    auto stream = Stream::open(*device, {.packet_size = 1500});
    ASSERT_TRUE(stream) << stream.error().message();
    EXPECT_EQ(fake.load32(bootstrap::SCDA), 0x7F000001u);
    EXPECT_NE(host_port(), 0);
    EXPECT_EQ(fake.load32(bootstrap::SCPS), bootstrap::SCPS_DO_NOT_FRAGMENT | 1500u);
}

TEST_F(StreamTest, KeepsThePacketSizeOfTheDeviceByDefault)
{
    auto stream = Stream::open(*device);
    ASSERT_TRUE(stream);
    EXPECT_EQ(fake.load32(bootstrap::SCPS), 1400u);
}

TEST_F(StreamTest, KnocksOnTheSourcePortForFirewalls)
{
    auto stream = Stream::open(*device);
    ASSERT_TRUE(stream);
    auto const deadline = steady_clock::now() + 1s;
    while (fake.stream_datagrams() == 0 and steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(5ms);
    }
    EXPECT_EQ(fake.stream_datagrams(), 1);
}

TEST_F(StreamTest, ClosesTheChannel)
{
    auto stream = Stream::open(*device);
    ASSERT_TRUE(stream);
    EXPECT_TRUE((*stream)->close());
    EXPECT_EQ(host_port(), 0);

    auto reopened = Stream::open(*device);
    ASSERT_TRUE(reopened);
    EXPECT_NE(host_port(), 0);
    reopened->reset();
    EXPECT_EQ(host_port(), 0);
}

TEST_F(StreamTest, NegotiatesTheLargestPacketSizeThePathCarries)
{
    fake.set_path_mtu(1500);
    auto stream = Stream::open(*device);
    ASSERT_TRUE(stream);
    auto size = (*stream)->negotiate_packet_size(9000);
    ASSERT_TRUE(size) << size.error().message();
    EXPECT_EQ(*size, 1500);
    EXPECT_EQ(fake.load32(bootstrap::SCPS), bootstrap::SCPS_DO_NOT_FRAGMENT | 1500u);
}

TEST_F(StreamTest, NegotiationFailsWhenNoTestPacketArrives)
{
    fake.set_path_mtu(500);
    auto stream = Stream::open(*device);
    ASSERT_TRUE(stream);
    auto size = (*stream)->negotiate_packet_size(1500);
    ASSERT_FALSE(size);
    EXPECT_EQ(size.error(), Errc::timeout);
}

TEST(Network, ReadsTheInterfaceMtu)
{
    auto mtu = interface_mtu(1); // the loopback interface comes first
    ASSERT_TRUE(mtu) << mtu.error().message();
    EXPECT_GE(*mtu, 576u);
    EXPECT_FALSE(interface_mtu(999999));
}

namespace
{
    std::vector<uint8_t> pattern(std::size_t size)
    {
        std::vector<uint8_t> bytes(size);
        for (std::size_t i = 0; i < size; ++i)
        {
            bytes[i] = static_cast<uint8_t>(i * 7 + i / 251);
        }
        return bytes;
    }

    class ReceiveTest : public StreamTest
    {
    protected:
        void SetUp() override
        {
            StreamTest::SetUp();
            auto opened = Stream::open(*device, {.packet_size = 1400, .frame_timeout = 50ms});
            ASSERT_TRUE(opened) << opened.error().message();
            stream = std::move(*opened);
        }

        std::unique_ptr<Stream> stream;
        std::vector<uint8_t> buffer = std::vector<uint8_t>(16384);
    };
}

TEST_F(ReceiveTest, ReceivesAFrameIntoTheQueuedBuffer)
{
    stream->queue(buffer);
    FrameSpec spec{.block_id = 7, .payload = pattern(5000), .width = 100, .height = 50, .timestamp = 2'500'000};
    fake.send_frame(spec);

    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->buffer.data(), buffer.data());
    EXPECT_EQ(frame->size, spec.payload.size());
    EXPECT_TRUE(std::equal(spec.payload.begin(), spec.payload.end(), buffer.begin()));
    EXPECT_EQ(frame->block_id, 7u);
    EXPECT_EQ(frame->width, 100u);
    EXPECT_EQ(frame->height, 50u);
    EXPECT_EQ(frame->pixel_format, 0x01080001u);
    EXPECT_EQ(frame->device_timestamp, 2500ms); // the fake's counter ticks at 1 MHz
}

TEST_F(ReceiveTest, ReadsExtendedBlockIds)
{
    stream->queue(buffer);
    fake.send_frame({.block_id = uint64_t{1} << 40, .payload = pattern(3000), .extended = true});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->block_id, uint64_t{1} << 40);
}

TEST_F(ReceiveTest, PlacesPayloadPacketsArrivingOutOfOrder)
{
    stream->queue(buffer);
    FrameSpec spec{.payload = pattern(9000), .reversed = true};
    fake.send_frame(spec);
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_TRUE(std::equal(spec.payload.begin(), spec.payload.end(), buffer.begin()));
}

TEST_F(ReceiveTest, ReportsMissingPacketsAfterTheFrameTimeout)
{
    stream->queue(buffer);
    fake.send_frame({.payload = pattern(5000), .lost = {2}});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::missing_packets);
}

TEST_F(ReceiveTest, CutsAPayloadLargerThanTheBuffer)
{
    std::vector<uint8_t> small(2000);
    stream->queue(small);
    fake.send_frame({.payload = pattern(5000)});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::too_large);
    EXPECT_EQ(frame->size, small.size());
}

TEST_F(ReceiveTest, AbortsAFrameTheDeviceReportsAnErrorFor)
{
    stream->queue(buffer);
    fake.send_frame({.payload = pattern(3000), .trailer_status = 0x8FFF});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::aborted);
}

TEST_F(ReceiveTest, ReturnsFramesInOrder)
{
    std::vector<uint8_t> second(16384);
    stream->queue(buffer);
    stream->queue(second);
    fake.send_frame({.block_id = 1, .payload = pattern(3000), .lost = {1}});
    fake.send_frame({.block_id = 2, .payload = pattern(3000)});
    auto first = stream->wait(1s);
    ASSERT_TRUE(first);
    EXPECT_EQ(first->block_id, 1u);
    EXPECT_EQ(first->status, FrameStatus::missing_packets);
    auto next = stream->wait(1s);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->block_id, 2u);
    EXPECT_EQ(next->status, FrameStatus::complete);
}

TEST_F(ReceiveTest, DropsAFrameThatFindsNoBuffer)
{
    fake.send_frame({.block_id = 1, .payload = pattern(3000)});
    EXPECT_EQ(stream->wait(100ms).error(), Errc::timeout);
    stream->queue(buffer);
    fake.send_frame({.block_id = 2, .payload = pattern(3000)});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->block_id, 2u);
}

TEST_F(ReceiveTest, IgnoresLatePacketsOfAFinishedFrame)
{
    stream->queue(buffer);
    fake.send_frame({.block_id = 5, .payload = pattern(3000)});
    ASSERT_TRUE(stream->wait(1s));
    std::vector<uint8_t> second(16384);
    stream->queue(second);
    fake.send_frame({.block_id = 5, .payload = pattern(3000)}); // a resend, too late
    EXPECT_EQ(stream->wait(100ms).error(), Errc::timeout);
}

TEST_F(ReceiveTest, FollowsLegacyBlockIdsAcrossTheirWrap)
{
    std::vector<uint8_t> second(16384);
    stream->queue(buffer);
    stream->queue(second);
    fake.send_frame({.block_id = 65535, .payload = pattern(3000)});
    fake.send_frame({.block_id = 1, .payload = pattern(3000)}); // 16-bit ids skip 0
    auto first = stream->wait(1s);
    ASSERT_TRUE(first);
    EXPECT_EQ(first->block_id, 65535u);
    auto next = stream->wait(1s);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->block_id, 1u);
}

TEST_F(ReceiveTest, TimesOutWithoutFrames)
{
    stream->queue(buffer);
    EXPECT_EQ(stream->wait(50ms).error(), Errc::timeout);
}

namespace
{
    class ResendTest : public StreamTest
    {
    protected:
        void SetUp() override
        {
            fake.store32(bootstrap::GVCP_CAPABILITY, bootstrap::CAPABILITY_WRITEMEM | bootstrap::CAPABILITY_PACKETRESEND);
            StreamTest::SetUp();
            auto opened = Stream::open(*device, {.packet_size = 1400, .frame_timeout = 100ms});
            ASSERT_TRUE(opened) << opened.error().message();
            stream = std::move(*opened);
            stream->queue(buffer);
        }

        int resends() const
        {
            return fake.received(gvcp::Command::packet_resend);
        }

        std::unique_ptr<Stream> stream;
        std::vector<uint8_t> buffer = std::vector<uint8_t>(16384);
        std::vector<uint8_t> const payload = pattern(9000); // 7 payload packets of 1364 bytes: ids 1 to 7
    };
}

TEST_F(ResendTest, ResendsLostPayloadPackets)
{
    fake.send_frame({.payload = payload, .lost = {2, 3}});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_TRUE(std::equal(payload.begin(), payload.end(), buffer.begin()));
    EXPECT_EQ(resends(), 1); // one request for the run 2-3
}

TEST_F(ResendTest, ResendsALostLeaderAndTheLastPayloadPacket)
{
    fake.send_frame({.payload = payload, .width = 64, .lost = {0, 7}});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->width, 64u);
    EXPECT_TRUE(std::equal(payload.begin(), payload.end(), buffer.begin()));
}

TEST_F(ResendTest, ResendsWithExtendedIds)
{
    fake.send_frame({.block_id = uint64_t{1} << 33, .payload = payload, .extended = true, .lost = {4}});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->block_id, uint64_t{1} << 33);
}

TEST_F(ResendTest, AsksAgainWhenTheResentPacketIsLost)
{
    fake.send_frame({.payload = payload, .lost = {2}, .lost_again = {2}});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(resends(), 2);
}

TEST_F(ResendTest, StopsAskingWhenTheDeviceNoLongerHoldsThePackets)
{
    fake.send_frame({.payload = payload, .lost = {2}, .forgotten = true});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::missing_packets);
    EXPECT_EQ(resends(), 1);
}

TEST_F(ResendTest, StaysWithinTheResendBudget)
{
    fake.send_frame({.payload = payload, .lost = {1, 2, 3, 4, 5}}); // more than a quarter of the frame
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::missing_packets);
    EXPECT_EQ(resends(), 0);
}

TEST_F(StreamTest, AsksForNoResendWhenTheDeviceCannotResend)
{
    auto stream = Stream::open(*device, {.packet_size = 1400, .frame_timeout = 50ms});
    ASSERT_TRUE(stream);
    std::vector<uint8_t> buffer(16384);
    (*stream)->queue(buffer);
    fake.send_frame({.payload = pattern(9000), .lost = {2}});
    auto frame = (*stream)->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::missing_packets);
    EXPECT_EQ(fake.received(gvcp::Command::packet_resend), 0);
}
