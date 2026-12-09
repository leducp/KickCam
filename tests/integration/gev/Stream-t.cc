#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <thread>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Device.h"
#include "kickcam/gev/Network.h"
#include "kickcam/gev/Stream.h"
#include "gev/Register32.h"
#include "gev/Bootstrap.h"
#include "gev/Gvsp.h"
#include "gev/Socket.h"
#include "FakeDevice.h"
#include "StoppableThread.h"
#include "common/allocations.h"
#include "common/helpers.h"
#include "finish.h"

using namespace kickcam;
using namespace kickcam::gev;

static_assert(Waitable<gev::Stream>);

namespace
{
    class StreamTest : public testing::Test
    {
    protected:
        void SetUp() override
        {
            auto opened = gev::Device::open(fake.endpoint(), LOOPBACK_CONTROL);
            ASSERT_TRUE(opened) << opened.error().message();
            device = std::move(*opened);
            ASSERT_TRUE(device->take_control(false));
        }

        uint16_t host_port() const
        {
            return static_cast<uint16_t>(fake.load32(bootstrap::SCP) & 0xFFFF);
        }

        FakeDevice fake;
        std::unique_ptr<gev::Device> device;
    };
}

TEST_F(StreamTest, OpensTheChannelTowardsTheHost)
{
    auto stream = gev::Stream::open(*device, {.packet_size = 1500});
    ASSERT_TRUE(stream) << stream.error().message();
    EXPECT_EQ(fake.load32(bootstrap::SCDA), 0x7F000001u);
    EXPECT_NE(host_port(), 0);
    EXPECT_EQ(fake.load32(bootstrap::SCPS), bootstrap::SCPS_DO_NOT_FRAGMENT | 1500u);
    EXPECT_EQ((*stream)->status().capture_mode, CaptureMode::copy);
}

TEST_F(StreamTest, ClosesWithoutTrafficToAGoneDevice)
{
    auto stream = gev::Stream::open(*device);
    ASSERT_TRUE(stream);
    ASSERT_TRUE(write32(*device, bootstrap::HEARTBEAT_TIMEOUT, 600));
    std::this_thread::sleep_for(250ms);
    for (int i = 0; i < 3; ++i)
    {
        fake.inject({Fault::drop_command});
    }
    EXPECT_EQ(error_of(device->heartbeat()), Errc::timeout);
    device->abandon();

    int const writes = fake.received(gvcp::Command::write_reg);
    EXPECT_TRUE((*stream)->close());
    stream->reset();
    EXPECT_EQ(fake.received(gvcp::Command::write_reg), writes);
}

TEST_F(StreamTest, KeepsThePacketSizeOfTheDeviceByDefault)
{
    auto stream = gev::Stream::open(*device);
    ASSERT_TRUE(stream);
    EXPECT_EQ(fake.load32(bootstrap::SCPS), 1400u);
}

TEST_F(StreamTest, KnocksOnTheSourcePortForFirewalls)
{
    auto stream = gev::Stream::open(*device);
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
    auto stream = gev::Stream::open(*device);
    ASSERT_TRUE(stream);
    EXPECT_TRUE((*stream)->close());
    EXPECT_EQ(host_port(), 0);

    auto reopened = gev::Stream::open(*device);
    ASSERT_TRUE(reopened);
    EXPECT_NE(host_port(), 0);
    reopened->reset();
    EXPECT_EQ(host_port(), 0);
}

TEST_F(StreamTest, NegotiatesTheLargestPacketSizeThePathCarries)
{
    fake.set_path_mtu(1500);
    auto stream = gev::Stream::open(*device);
    ASSERT_TRUE(stream);
    auto size = tools::until_done([&] { return (*stream)->negotiate_packet_size(9000); }, **stream);
    ASSERT_TRUE(size) << size.error().message();
    EXPECT_EQ(*size, 1500);
    EXPECT_EQ(fake.load32(bootstrap::SCPS), bootstrap::SCPS_DO_NOT_FRAGMENT | 1500u);
}

TEST_F(StreamTest, NegotiationFailsWhenNoTestPacketArrives)
{
    fake.set_path_mtu(500);
    auto stream = gev::Stream::open(*device);
    ASSERT_TRUE(stream);
    auto size = tools::until_done([&] { return (*stream)->negotiate_packet_size(1500); }, **stream);
    ASSERT_FALSE(size);
    EXPECT_EQ(size.error(), Errc::timeout);
    EXPECT_EQ(fake.load32(bootstrap::SCPS), 1400u);
}

TEST_F(StreamTest, RestoresTheSizeInAStepOfItsOwnAfterAFailedProbe)
{
    auto stream = gev::Stream::open(*device);
    ASSERT_TRUE(stream);
    ASSERT_EQ(error_of((*stream)->negotiate_packet_size(1500)), Errc::again);
    fake.inject({Fault::status, {}, gvcp::status::INVALID_ADDRESS});
    int const writes = fake.received(gvcp::Command::write_reg);
    EXPECT_EQ(error_of((*stream)->negotiate_packet_size(1500)), Errc::again);
    EXPECT_EQ(fake.received(gvcp::Command::write_reg), writes + 1);
    EXPECT_EQ(error_of((*stream)->negotiate_packet_size(1500)), Errc::invalid_address);
    EXPECT_EQ(fake.received(gvcp::Command::write_reg), writes + 2);
    EXPECT_EQ(fake.load32(bootstrap::SCPS), 1400u);
}

TEST_F(StreamTest, ClosingDuringANegotiationRestoresThePacketSize)
{
    fake.set_path_mtu(1500);
    auto stream = gev::Stream::open(*device);
    ASSERT_TRUE(stream);
    ASSERT_EQ(error_of((*stream)->negotiate_packet_size(9000)), Errc::again);
    ASSERT_EQ(error_of((*stream)->negotiate_packet_size(9000)), Errc::again);
    EXPECT_NE(fake.load32(bootstrap::SCPS), 1400u);
    EXPECT_EQ(error_of((*stream)->close()), Errc::again);
    EXPECT_EQ(fake.load32(bootstrap::SCPS), 1400u);
    EXPECT_NE(host_port(), 0);
    EXPECT_TRUE((*stream)->close());
    EXPECT_EQ(host_port(), 0);
}

TEST_F(StreamTest, DestructionDuringANegotiationRestoresThePacketSize)
{
    fake.set_path_mtu(1500);
    auto stream = gev::Stream::open(*device);
    ASSERT_TRUE(stream);
    ASSERT_EQ(error_of((*stream)->negotiate_packet_size(9000)), Errc::again);
    ASSERT_EQ(error_of((*stream)->negotiate_packet_size(9000)), Errc::again);
    stream->reset();
    EXPECT_EQ(fake.load32(bootstrap::SCPS), 1400u);
    EXPECT_EQ(host_port(), 0);
}

TEST_F(StreamTest, RefusesAPacketSizeThatLeavesNoRoomForData)
{
    fake.store32(bootstrap::SCPS, 48);
    auto stream = gev::Stream::open(*device);
    ASSERT_FALSE(stream);
    EXPECT_EQ(stream.error(), Errc::protocol_error);
}

TEST_F(StreamTest, FailsToOpenWhenTheDeviceRefusesACommand)
{
    for (int answered = 0; answered < 9; ++answered)
    {
        for (int i = 0; i < answered; ++i)
        {
            fake.inject({Fault::delay});
        }
        fake.inject({Fault::status, {}, gvcp::status::ACCESS_DENIED});
        auto stream = gev::Stream::open(*device);
        ASSERT_FALSE(stream) << answered;
        EXPECT_EQ(stream.error(), Errc::access_denied);
    }
}

TEST_F(StreamTest, OpensWithoutTheRegistersOptionalBeforeVersion2)
{
    for (int i = 0; i < 4; ++i)
    {
        fake.inject({Fault::delay});
    }
    fake.inject({Fault::status, {}, gvcp::status::INVALID_ADDRESS}); // timestamp tick frequency
    fake.inject({Fault::status, {}, gvcp::status::INVALID_ADDRESS});
    fake.inject({Fault::delay});
    fake.inject({Fault::status, {}, gvcp::status::NOT_IMPLEMENTED}); // streaming capability
    auto stream = gev::Stream::open(*device);
    ASSERT_TRUE(stream) << stream.error().message();
    std::vector<uint8_t> buffer(16384);
    (*stream)->queue(buffer);
    fake.send_frame({.block_id = 1, .payload = pattern(3000), .timestamp = 2'500'000'000});
    auto frame = (*stream)->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->device_timestamp, 0ns);
    EXPECT_EQ(fake.stream_datagrams(), 0);
}

TEST(Network, ReadsTheInterfaceMtu)
{
    auto mtu = interface_mtu(1); // the loopback interface comes first
    ASSERT_TRUE(mtu) << mtu.error().message();
    EXPECT_GE(*mtu, 576u);
    EXPECT_EQ(error_of(interface_mtu(999999)), std::errc::no_such_device_or_address);
}

namespace
{
    class ReceiveTest : public StreamTest
    {
    protected:
        void SetUp() override
        {
            StreamTest::SetUp();
            auto opened = gev::Stream::open(*device, {.packet_size = 1400, .frame_timeout = 50ms});
            ASSERT_TRUE(opened) << opened.error().message();
            stream = std::move(*opened);
        }

        std::unique_ptr<gev::Stream> stream;
        std::vector<uint8_t> buffer = std::vector<uint8_t>(16384);
    };
}

TEST_F(ReceiveTest, ReceivesAFrameIntoTheQueuedBuffer)
{
    stream->queue(buffer);
    FrameSpec spec{.block_id = 7, .payload = pattern(5000), .width = 100, .height = 50, .timestamp = 2'500'000'000};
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
    EXPECT_EQ(frame->pixel_format, pfnc::Mono8);
    EXPECT_EQ(frame->device_timestamp, 2500ms); // the fake's counter ticks at 1 GHz
    EXPECT_EQ(frame->capture_timestamp, steady_clock::time_point{});
    EXPECT_EQ(frame->capture_event, CaptureEvent::unknown);
}

TEST_F(ReceiveTest, TakesTheActualHeightFromTheImageTrailer)
{
    stream->queue(buffer);
    fake.send_frame({.block_id = 1, .payload = pattern(3000), .width = 100, .height = 50, .trailer_height = 30});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->height, 30u);

    stream->queue(buffer);
    fake.send_frame({.block_id = 2, .payload = pattern(3000), .width = 100, .height = 50, .trailer_height = 60});
    frame = stream->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::aborted);
}

TEST_F(ReceiveTest, ReadsAnOutOfRangeTimestampAsNone)
{
    stream->queue(buffer);
    fake.send_frame({.payload = pattern(3000), .timestamp = UINT64_MAX});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->device_timestamp, 0ns);
}

TEST_F(StreamTest, ScalesTheTimestampOfAFastCounter)
{
    fake.store32(bootstrap::TIMESTAMP_TICK_FREQUENCY_HIGH, 5);
    fake.store32(bootstrap::TIMESTAMP_TICK_FREQUENCY_LOW, 3'525'163'520); // 25 GHz
    auto stream = gev::Stream::open(*device, {.packet_size = 1400, .frame_timeout = 50ms});
    ASSERT_TRUE(stream) << stream.error().message();
    std::vector<uint8_t> buffer(16384);
    (*stream)->queue(buffer);
    fake.send_frame({.payload = pattern(3000), .timestamp = 20'000'000'000});
    auto frame = (*stream)->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->device_timestamp, 800ms);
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

TEST_F(ReceiveTest, ReportsMissingPacketsAfterTheFrameTimeoutWhenTheDeviceCannotResend)
{
    stream->queue(buffer);
    fake.send_frame({.payload = pattern(9000), .lost = {2}});
    auto const sent = steady_clock::now();
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::missing_packets);
    EXPECT_GE(steady_clock::now() - sent, 50ms);
    EXPECT_EQ(fake.received(gvcp::Command::packet_resend), 0);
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

TEST_F(StreamTest, AbortsAtOnceAFrameTheDeviceReportsAnErrorFor)
{
    auto stream = gev::Stream::open(*device, {.packet_size = 1400, .frame_timeout = 1s});
    ASSERT_TRUE(stream);
    std::vector<uint8_t> buffer(16384);
    (*stream)->queue(buffer);
    fake.send_frame({.payload = pattern(3000), .trailer_status = 0x8FFF});
    auto frame = (*stream)->wait(500ms);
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

TEST_F(ReceiveTest, ReadinessWakesForPacketsTimersAndFinishedFrames)
{
    std::vector<uint8_t> second(16384);
    stream->queue(buffer);
    stream->queue(second);
    EXPECT_GE(polled(*stream), 0);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::max());

    fake.send_frame({.block_id = 1, .payload = pattern(3000), .lost = {1}});
    fake.send_frame({.block_id = 2, .payload = pattern(3000)});
    auto const start = steady_clock::now();
    auto first = wait_ready(*stream, 1s);
    ASSERT_TRUE(first) << first.error().message();
    EXPECT_LT(steady_clock::now() - start, 500ms);
    EXPECT_EQ(first->block_id, 1u);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::min());
    auto next = stream->wait(0ns);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->block_id, 2u);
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

TEST_F(ReceiveTest, CountsCompleteIncompleteAndDroppedFrames)
{
    fake.send_frame({.block_id = 1, .payload = pattern(3000)});
    EXPECT_EQ(stream->wait(100ms).error(), Errc::timeout);
    std::vector<uint8_t> second(16384);
    stream->queue(buffer);
    stream->queue(second);
    fake.send_frame({.block_id = 2, .payload = pattern(3000), .lost = {1}});
    fake.send_frame({.block_id = 3, .payload = pattern(3000)});
    ASSERT_TRUE(stream->wait(1s));
    ASSERT_TRUE(stream->wait(1s));

    StreamStatus const status = stream->status();
    EXPECT_EQ(status.frames_complete, 1u);
    EXPECT_EQ(status.frames_incomplete, 1u);
    EXPECT_EQ(status.frames_dropped, 1u);
    EXPECT_EQ(status.packet_size, 1400u);
    EXPECT_GT(status.receive_buffer, 0);
}

TEST_F(ReceiveTest, IgnoresLatePacketsOfAFinishedFrame)
{
    stream->queue(buffer);
    fake.send_frame({.block_id = 5, .payload = pattern(3000)});
    ASSERT_TRUE(stream->wait(1s));
    std::vector<uint8_t> second(16384);
    stream->queue(second);
    fake.send_frame({.block_id = 5, .payload = pattern(3000), .marked_resent = true});
    EXPECT_EQ(stream->wait(100ms).error(), Errc::timeout);
}

TEST_F(ReceiveTest, FollowsBlockIdsThatRestartWithTheAcquisition)
{
    stream->queue(buffer);
    fake.send_frame({.block_id = 10, .payload = pattern(3000)});
    ASSERT_TRUE(stream->wait(1s));
    std::vector<uint8_t> second(16384);
    stream->queue(second);
    fake.send_frame({.block_id = 1, .payload = pattern(3000)});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->block_id, 1u);
    EXPECT_EQ(frame->status, FrameStatus::complete);
}

TEST_F(ReceiveTest, DropsTheRestOfABlockThatFoundNoBuffer)
{
    fake.send_frame({.block_id = 1, .payload = pattern(9000), .lost = {4, 5, 6, 7, 8}});
    auto dropped = stream->wait(20ms);
    ASSERT_FALSE(dropped);
    EXPECT_EQ(dropped.error(), Errc::timeout);
    stream->queue(buffer);
    fake.send_frame({.block_id = 1, .payload = pattern(9000), .lost = {0, 1, 2, 3}});
    fake.send_frame({.block_id = 2, .payload = pattern(9000)});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->block_id, 2u);
    EXPECT_EQ(frame->status, FrameStatus::complete);
}

TEST_F(ReceiveTest, TakesTheIdOfARefusedBlockAgainOnceItIsQuiet)
{
    fake.send_frame({.block_id = 7, .payload = pattern(3000)});
    EXPECT_EQ(error_of(stream->wait(100ms)), Errc::timeout);
    stream->queue(buffer);
    fake.send_frame({.block_id = 7, .payload = pattern(3000)}); // the 16-bit id wrapped
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->block_id, 7u);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(stream->status().frames_dropped, 1u);
}

TEST_F(ReceiveTest, DropsInterleavedBlocksThatFoundNoBufferOnce)
{
    fake.send_frame({.block_id = 1, .payload = pattern(9000), .lost = {4, 5, 6, 7, 8}});
    fake.send_frame({.block_id = 2, .payload = pattern(9000), .lost = {4, 5, 6, 7, 8}});
    fake.send_frame({.block_id = 1, .payload = pattern(9000), .lost = {0, 1, 2, 3, 7, 8}});
    EXPECT_EQ(error_of(stream->wait(20ms)), Errc::timeout);
    stream->queue(buffer);
    fake.send_frame({.block_id = 2, .payload = pattern(9000), .lost = {0, 1, 2, 3}});
    fake.send_frame({.block_id = 3, .payload = pattern(9000)});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->block_id, 3u);
    EXPECT_EQ(stream->status().frames_dropped, 2u);
}

TEST_F(ReceiveTest, LeavesTheBuffersAloneOnceClosed)
{
    stream->queue(buffer);
    fake.send_frame({.payload = pattern(3000)});
    std::array<bool, 1> ready{};
    std::array const set{readiness(*stream)};
    ASSERT_TRUE(wait_any(set, ready, steady_clock::now() + 1s));
    ASSERT_TRUE(ready[0]);
    ASSERT_TRUE(stream->close());
    EXPECT_TRUE(readiness(*stream).fds.empty());
    EXPECT_EQ(error_of(stream->wait(100ms)), Errc::timeout);
    EXPECT_TRUE(std::ranges::all_of(buffer, [](uint8_t byte) { return byte == 0; }));
}

TEST_F(ReceiveTest, WaitsForTheDataOfALeaderSentBeforeTheExposure)
{
    stream->queue(buffer);
    FrameSpec const spec{.payload = pattern(3000), .lost = {1, 2, 3, 4}}; // payload ids 1 to 3, trailer 4
    fake.send_frame(spec);
    auto early = stream->wait(150ms);
    ASSERT_FALSE(early);
    EXPECT_EQ(early.error(), Errc::timeout);
    fake.send_frame({.payload = spec.payload, .lost = {0}});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_TRUE(std::equal(spec.payload.begin(), spec.payload.end(), buffer.begin()));
}

TEST_F(ReceiveTest, TakesTheStrideFromThePacketsTheDeviceSends)
{
    for (std::size_t stride : {1000, 1600})
    {
        stream->queue(buffer);
        FrameSpec const spec{.payload = pattern(5000), .stride = stride};
        fake.send_frame(spec);
        std::size_t const before = allocations();
        auto frame = stream->wait(1s);
        EXPECT_EQ(allocations() - before, 0u) << stride;
        ASSERT_TRUE(frame);
        EXPECT_EQ(frame->status, FrameStatus::complete);
        EXPECT_EQ(frame->size, spec.payload.size());
        EXPECT_TRUE(std::equal(spec.payload.begin(), spec.payload.end(), buffer.begin()));
    }
}

TEST_F(ReceiveTest, AbortsAFrameWithAShortPacketInsideItsPayload)
{
    stream->queue(buffer);
    fake.send_frame({.payload = pattern(5000), .shortened = 2});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::aborted);
    EXPECT_EQ(stream->status().frames_incomplete, 1u);
}

TEST_F(ReceiveTest, KeepsTheFirstCopyOfADuplicatePacket)
{
    stream->queue(buffer);
    auto const payload = pattern(3000);
    fake.send_frame({.payload = payload, .lost = {4}}); // payload ids 1 to 3, trailer 4
    std::vector<uint8_t> other(payload.size(), 0xAA);
    fake.send_frame({.payload = other});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_TRUE(std::equal(payload.begin(), payload.end(), buffer.begin()));
}

TEST_F(ReceiveTest, ReturnsAtTheDeadlineWhilePacketsKeepArriving)
{
    // The four senders stop after 2 s even if wait never returns.
    Endpoint const stream_end{{{127, 0, 0, 1}}, host_port(), 0};
    auto flood = [&](StoppableThread::Token stop)
    {
        Socket socket = open_socket();
        std::array<uint8_t, gvsp::EXTENDED_HEADER_SIZE> out;
        gvsp::Packet const header{.status = 0, .flag = 0, .block_id = 1, .packet_id = 1, .format = gvsp::Format::payload, .extended = true, .resent = false, .data = {}};
        auto const packet = gvsp::encode(out, header);
        auto const end = steady_clock::now() + 2s;
        while (not stop.stop_requested() and steady_clock::now() < end)
        {
            std::ignore = socket.send(stream_end, packet);
        }
    };
    std::deque<StoppableThread> floods;
    for (int i = 0; i < 4; ++i)
    {
        floods.emplace_back(flood);
    }
    std::this_thread::sleep_for(20ms);
    auto const start = steady_clock::now();
    auto dropped = stream->wait(0ns);
    EXPECT_LT(steady_clock::now() - start, 500ms);
    ASSERT_FALSE(dropped);
    EXPECT_EQ(dropped.error(), Errc::timeout);
}

TEST_F(ReceiveTest, ZeroTimeoutTakesTheFrameAlreadyQueued)
{
    stream->queue(buffer);
    fake.send_frame({.payload = pattern(3000)});
    std::this_thread::sleep_for(50ms);
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
}

TEST_F(ReceiveTest, WaitsWithoutLimit)
{
    stream->queue(buffer);
    auto send_later = [this]
    {
        std::this_thread::sleep_for(50ms);
        fake.send_frame({.payload = pattern(3000)});
    };
    StoppableThread device{send_later};
    auto frame = stream->wait(nanoseconds::max());
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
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
    std::vector<uint8_t> datagram(uint8_t format, uint8_t packet_id, std::vector<uint8_t> const& body)
    {
        std::vector<uint8_t> bytes{0x00, 0x00, 0x00, 0x00, static_cast<uint8_t>(0x80 | format), 0x00, 0x00, 0x00,
                                   0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, packet_id};
        bytes.insert(bytes.end(), body.begin(), body.end());
        return bytes;
    }

    class JpegTest : public ReceiveTest
    {
    protected:
        void send_block(std::vector<uint8_t> const& data, bool padded, uint16_t trailer_type, uint16_t payload_type = gvsp::JPEG)
        {
            Endpoint const to{{{127, 0, 0, 1}}, host_port(), 0};
            std::vector<uint8_t> const leader{0x00, 0x01, static_cast<uint8_t>(payload_type >> 8), static_cast<uint8_t>(payload_type), // EnumCS
                                              0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0xC4, // timestamp 2500
                                              0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, // at most 1024 bytes
                                              0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0xE8, // tick frequency 1 kHz
                                              0x00, 0x00, 0x00, 0x12};                        // sYCC
            ASSERT_TRUE(socket.send(to, datagram(1, 0, leader)));
            uint8_t id = 1;
            for (std::size_t offset = 0; offset < data.size(); offset += 64, ++id)
            {
                std::vector<uint8_t> chunk(data.begin() + static_cast<std::ptrdiff_t>(offset),
                                           data.begin() + static_cast<std::ptrdiff_t>(std::min(offset + 64, data.size())));
                if (padded)
                {
                    chunk.resize(64);
                }
                ASSERT_TRUE(socket.send(to, datagram(3, id, chunk)));
            }
            ASSERT_TRUE(socket.send(to, datagram(2, id, {0x00, 0x00, static_cast<uint8_t>(trailer_type >> 8), static_cast<uint8_t>(trailer_type)})));
        }

        Socket socket = open_socket();
        std::vector<uint8_t> const data = jpeg_stream(32, 16, 3, 45); // 100 bytes: two payload packets
    };
}

TEST_F(JpegTest, ReceivesAHandWrittenBlock)
{
    stream->queue(buffer);
    ASSERT_NO_FATAL_FAILURE(send_block(data, false, 0x06));
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->block_id, 5u);
    EXPECT_EQ(frame->pixel_format, pfnc::JPEG);
    EXPECT_EQ(frame->width, 32u);
    EXPECT_EQ(frame->height, 16u);
    ASSERT_EQ(frame->size, data.size());
    EXPECT_TRUE(std::equal(data.begin(), data.end(), buffer.begin()));
    EXPECT_EQ(frame->device_timestamp, 2500ms);
}

TEST_F(JpegTest, EndsAPaddedBlockAtEoi)
{
    stream->queue(buffer);
    ASSERT_NO_FATAL_FAILURE(send_block(data, true, 0x06));
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->size, data.size());
}

TEST_F(JpegTest, ReceivesJpegInExtendedChunkMode)
{
    stream->queue(buffer);
    std::vector<uint8_t> chunks = data;
    chunks.insert(chunks.end(), {0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x64}); // the JPEG chunk's ID and length
    ASSERT_NO_FATAL_FAILURE(send_block(chunks, false, 0x4006, 0x4006));
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->pixel_format, pfnc::JPEG);
    EXPECT_EQ(frame->width, 32u);
    EXPECT_EQ(frame->size, data.size());
}

TEST_F(JpegTest, AbortsABlockWhoseTrailerIsNotJpeg)
{
    stream->queue(buffer);
    ASSERT_NO_FATAL_FAILURE(send_block(data, false, 0x01));
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::aborted);
}

TEST_F(JpegTest, AbortsJpegWithLegacyIdsOrWithoutFrameHeaderOrEnd)
{
    auto const no_end = std::vector<uint8_t>(data.begin(), data.end() - 2);
    std::vector<FrameSpec> const specs{
        {.block_id = 1, .payload = data, .jpeg = true},
        {.block_id = 2, .payload = pattern(3000), .extended = true, .jpeg = true},
        {.block_id = 3, .payload = no_end, .extended = true, .jpeg = true, .padded = true},
        {.block_id = 4, .payload = no_end, .extended = true, .stride = 64, .jpeg = true}, // short last packet
    };
    for (auto const& spec : specs)
    {
        stream->queue(buffer);
        fake.send_frame(spec);
        auto frame = stream->wait(1s);
        ASSERT_TRUE(frame) << frame.error().message();
        EXPECT_EQ(frame->block_id, spec.block_id);
        EXPECT_EQ(frame->status, FrameStatus::aborted);
    }
}

TEST_F(JpegTest, PaddingPastTheBufferEndIsNoCut)
{
    auto const large = jpeg_stream(1600, 1200, 3, 3000); // payload packets of 1352 bytes, the third one padded
    std::vector<uint8_t> small(3500);
    stream->queue(small);
    fake.send_frame({.payload = large, .extended = true, .jpeg = true, .padded = true});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->size, large.size());
    EXPECT_EQ(frame->width, 1600u);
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
            // Allow time for the first reply under load so a second retry cannot change the count.
            auto opened = gev::Stream::open(*device, {.packet_size = 1400, .frame_timeout = 400ms, .resend_timeout = 100ms});
            ASSERT_TRUE(opened) << opened.error().message();
            stream = std::move(*opened);
            stream->queue(buffer);
        }

        int resends() const
        {
            return fake.received(gvcp::Command::packet_resend);
        }

        std::unique_ptr<gev::Stream> stream;
        std::vector<uint8_t> const payload = pattern(9000); // 7 payload packets of 1364 bytes: ids 1 to 7, trailer 8
        std::vector<uint8_t> buffer = std::vector<uint8_t>(payload.size());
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

TEST_F(ResendTest, AsksForALostTrailer)
{
    fake.send_frame({.payload = payload, .lost = {8}});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(resends(), 1);
}

TEST_F(ResendTest, IgnoresALateUnmarkedCopyOfAResentLeader)
{
    std::vector<uint8_t> second(payload.size());
    stream->queue(second);
    fake.send_frame({.block_id = 1, .payload = payload, .lost = {0}});
    auto first = stream->wait(1s);
    ASSERT_TRUE(first);
    EXPECT_EQ(first->block_id, 1u);
    EXPECT_EQ(first->status, FrameStatus::complete);
    // The answer to a second request for the leader, with status SUCCESS as from a legacy device.
    fake.send_frame({.block_id = 1, .payload = payload, .lost = {1, 2, 3, 4, 5, 6, 7, 8}});
    fake.send_frame({.block_id = 2, .payload = payload});
    auto next = stream->wait(1s);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->block_id, 2u);
    EXPECT_EQ(next->status, FrameStatus::complete);
    EXPECT_EQ(error_of(stream->wait(500ms)), Errc::timeout);
}

TEST_F(ResendTest, AsksForTheLostEndOfAFrame)
{
    fake.send_frame({.payload = payload, .lost = {7, 8}});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_TRUE(std::equal(payload.begin(), payload.end(), buffer.begin()));
    EXPECT_EQ(resends(), 1);
}

TEST_F(ResendTest, HoldsANewerFrameWhileAnOlderOneWaitsForAResend)
{
    std::vector<uint8_t> second(payload.size());
    stream->queue(second);
    fake.send_frame({.block_id = 1, .payload = payload, .lost = {2}});
    fake.send_frame({.block_id = 2, .payload = payload});
    auto first = stream->wait(1s);
    ASSERT_TRUE(first);
    EXPECT_EQ(first->block_id, 1u);
    EXPECT_EQ(first->status, FrameStatus::complete);
    auto next = stream->wait(1s);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->block_id, 2u);
    EXPECT_EQ(next->status, FrameStatus::complete);
}

TEST_F(StreamTest, AsksForTheEndOfAFrameOnceTheNextOneStarts)
{
    fake.store32(bootstrap::GVCP_CAPABILITY, bootstrap::CAPABILITY_WRITEMEM | bootstrap::CAPABILITY_PACKETRESEND);
    // resend_timeout past frame_timeout: only the next frame can ask for the end of the first.
    auto stream = gev::Stream::open(*device, {.packet_size = 1400, .frame_timeout = 300ms, .resend_timeout = 1s});
    ASSERT_TRUE(stream);
    auto const payload = pattern(9000);
    std::vector<uint8_t> first(payload.size());
    std::vector<uint8_t> second(payload.size());
    (*stream)->queue(first);
    (*stream)->queue(second);
    fake.send_frame({.block_id = 1, .payload = payload, .lost = {7, 8}});
    fake.send_frame({.block_id = 2, .payload = payload});
    for (uint64_t block_id : {1, 2})
    {
        auto frame = (*stream)->wait(1s);
        ASSERT_TRUE(frame);
        EXPECT_EQ(frame->block_id, block_id);
        EXPECT_EQ(frame->status, FrameStatus::complete);
    }
}

TEST_F(ResendTest, AllocatesNothingWhileReceiving)
{
    fake.send_frame({.payload = payload, .lost = {2}});
    std::size_t const before = allocations();
    auto frame = stream->wait(1s);
    std::size_t const during = allocations() - before;
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(during, 0u);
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

TEST_F(ResendTest, RecoversTheEndOfASmallJpegInALargeBuffer)
{
    std::vector<uint8_t> large(3'840'000);
    auto const data = jpeg_stream(1600, 1200, 3, 9000); // payload packets 1 to 7, trailer 8
    std::vector<std::vector<uint32_t>> const losses{{8}, {7, 8}};
    for (uint64_t block_id : {1, 2})
    {
        stream->queue(large);
        fake.send_frame({.block_id = block_id, .payload = data, .extended = true, .lost = losses[block_id - 1], .jpeg = true});
        auto frame = stream->wait(1s);
        ASSERT_TRUE(frame) << frame.error().message();
        EXPECT_EQ(frame->buffer.data(), large.data());
        EXPECT_EQ(frame->status, FrameStatus::complete);
        EXPECT_EQ(frame->size, data.size());
    }
    EXPECT_EQ(resends(), 2);
}
