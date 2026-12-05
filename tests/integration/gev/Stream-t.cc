#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <deque>
#include <new>
#include <thread>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Device.h"
#include "kickcam/gev/Network.h"
#include "kickcam/gev/Stream.h"
#include "gev/Bootstrap.h"
#include "gev/Gvsp.h"
#include "gev/Socket.h"
#include "FakeDevice.h"
#include "StoppableThread.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::gev;

namespace
{
    // Per thread, so that the fake device's thread does not count.
    thread_local std::size_t allocations = 0;
}

void* operator new(std::size_t size, std::nothrow_t const&) noexcept
{
    ++allocations;
    return std::malloc(std::max<std::size_t>(size, 1));
}

void* operator new(std::size_t size)
{
    void* memory = operator new(size, std::nothrow);
    if (memory == nullptr)
    {
        std::abort();
    }
    return memory;
}

// GCC sees the free of a pointer from operator new, which this replacement takes from malloc.
#if defined(__GNUC__) and not defined(__clang__)
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif

void operator delete(void* memory) noexcept
{
    std::free(memory);
}

void operator delete(void* memory, std::size_t) noexcept
{
    std::free(memory);
}

void operator delete(void* memory, std::nothrow_t const&) noexcept
{
    std::free(memory);
}

namespace
{
    class StreamTest : public testing::Test
    {
    protected:
        void SetUp() override
        {
            auto opened = gev::Device::open(fake.endpoint(), {.timeout = 50ms, .retries = 2});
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
    auto size = (*stream)->negotiate_packet_size(9000);
    ASSERT_TRUE(size) << size.error().message();
    EXPECT_EQ(*size, 1500);
    EXPECT_EQ(fake.load32(bootstrap::SCPS), bootstrap::SCPS_DO_NOT_FRAGMENT | 1500u);
}

TEST_F(StreamTest, NegotiationFailsWhenNoTestPacketArrives)
{
    fake.set_path_mtu(500);
    auto stream = gev::Stream::open(*device);
    ASSERT_TRUE(stream);
    auto size = (*stream)->negotiate_packet_size(1500);
    ASSERT_FALSE(size);
    EXPECT_EQ(size.error(), Errc::timeout);
    EXPECT_EQ(fake.load32(bootstrap::SCPS), 1400u);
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
    // Opening sends 9 commands.
    for (int answered = 0; answered < 9; ++answered)
    {
        for (int i = 0; i < answered; ++i)
        {
            fake.inject({Fault::delay});
        }
        fake.inject({Fault::status, {}, gvcp::status::INVALID_ADDRESS});
        auto stream = gev::Stream::open(*device);
        ASSERT_FALSE(stream) << answered;
        EXPECT_EQ(stream.error(), Errc::invalid_address);
    }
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
    fake.send_frame({.block_id = 5, .payload = pattern(3000), .marked_resent = true}); // too late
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
    // 7 payload packets of 1364 bytes: ids 1 to 7, trailer 8.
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
        auto frame = stream->wait(1s);
        ASSERT_TRUE(frame);
        EXPECT_EQ(frame->status, FrameStatus::complete);
        EXPECT_EQ(frame->size, spec.payload.size());
        EXPECT_TRUE(std::equal(spec.payload.begin(), spec.payload.end(), buffer.begin()));
        StreamStatistics const statistics = stream->statistics();
        EXPECT_EQ(statistics.expected_stride, 1364u);
        EXPECT_EQ(statistics.observed_stride, stride);
        EXPECT_EQ(statistics.stride_mismatches, 0u);
    }
}

TEST_F(ReceiveTest, AbortsAFrameWithAShortPacketInsideItsPayload)
{
    stream->queue(buffer);
    fake.send_frame({.payload = pattern(5000), .shortened = 2});
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::aborted);
    EXPECT_EQ(stream->statistics().stride_mismatches, 1u);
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
    // Four senders outpace the receiver; with no buffer queued, their block is dropped. They stop after 2 s should
    // wait never return.
    Endpoint const stream_end{{{127, 0, 0, 1}}, host_port(), 0};
    auto flood = [&](StoppableThread::Token stop)
    {
        Socket socket = open_socket();
        std::array<uint8_t, gvsp::EXTENDED_HEADER_SIZE> out;
        gvsp::Packet const header{.status = 0, .flag = 0, .block_id = 1, .packet_id = 1, .format = gvsp::Format::payload, .extended = true, .data = {}};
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
    class ResendTest : public StreamTest
    {
    protected:
        void SetUp() override
        {
            fake.store32(bootstrap::GVCP_CAPABILITY, bootstrap::CAPABILITY_WRITEMEM | bootstrap::CAPABILITY_PACKETRESEND);
            StreamTest::SetUp();
            // A resend_timeout well past the answer time keeps the resend counts exact under load.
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
    std::size_t const before = allocations;
    auto frame = stream->wait(1s);
    std::size_t const during = allocations - before;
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
