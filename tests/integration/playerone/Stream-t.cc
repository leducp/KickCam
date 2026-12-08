#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <memory>
#include <utility>
#include <vector>

#include "common/FakePlayerOne.h"
#include "common/allocations.h"
#include "common/helpers.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/Readiness.h"
#include "kickcam/genapi/NodeMap.h"
#include "playerone/CameraDevice.h"
#include "finish.h"

using namespace kickcam;
using namespace kickcam::genapi;
using namespace kickcam::playerone;

static_assert(Waitable<playerone::Stream>);

namespace
{
    constexpr uint32_t WIDTH = 640;
    constexpr uint32_t HEIGHT = 480;

    class PlayerOneStream : public testing::Test
    {
    protected:
        void SetUp() override
        {
            auto owned = std::make_unique<FakePlayerOne>();
            camera = owned.get();
            auto opened = tools::finish(open_device(std::move(owned), SATURN_C_SQR, "Player One", "Saturn-C SQR"));
            ASSERT_TRUE(opened);
            device = std::move(*opened);
            auto xml = device->xml();
            ASSERT_TRUE(xml);
            auto parsed = NodeMap::parse(*xml, *device);
            ASSERT_TRUE(parsed) << parsed.error().message();
            map = std::make_unique<NodeMap>(std::move(*parsed));
            ASSERT_TRUE(map->get<Integer>("Width")->set(WIDTH));
            ASSERT_TRUE(map->get<Integer>("Height")->set(HEIGHT));
            open({64 * 1024});
        }

        void TearDown() override
        {
            stream.reset();
        }

        void open(StreamOptions options)
        {
            stream.reset();
            auto opened = open_stream(*device, options, 0);
            ASSERT_TRUE(opened);
            stream = std::move(*opened);
        }

        std::size_t payload()
        {
            return static_cast<std::size_t>(map->get<Integer>("PayloadSize")->get().value());
        }

        std::span<uint8_t> buffer(std::size_t size)
        {
            buffers.emplace_back(size, 0xEE);
            return buffers.back();
        }

        result<void> start()
        {
            return map->get<Command>("AcquisitionStart")->execute();
        }

        result<void> stop()
        {
            return map->get<Command>("AcquisitionStop")->execute();
        }

        result<Frame> take(nanoseconds timeout)
        {
            std::array<bool, 1> ready{};
            auto const deadline = steady_clock::now() + timeout;
            while (true)
            {
                auto frame = stream->wait(std::max(0ns, deadline - steady_clock::now()));
                if (frame or frame.error() != Errc::timeout or steady_clock::now() >= deadline)
                {
                    return frame;
                }
                std::array const set{readiness(*stream)};
                auto waited = wait_any(set, ready, deadline);
                if (not waited)
                {
                    return std::unexpected(waited.error());
                }
            }
        }

        result<Frame> wait_arriving(nanoseconds timeout)
        {
            std::array<bool, 1> ready{};
            auto const deadline = steady_clock::now() + timeout;
            while (steady_clock::now() < deadline)
            {
                camera->arrive(64);
                std::array const set{readiness(*stream)};
                auto waited = wait_any(set, ready, deadline);
                if (not waited)
                {
                    return std::unexpected(waited.error());
                }
                if (not ready[0])
                {
                    continue;
                }
                auto frame = stream->wait(0ns);
                if (frame or frame.error() != Errc::timeout)
                {
                    return frame;
                }
            }
            return make_unexpected(Errc::timeout);
        }

        // A step never runs before its time. A loaded machine runs it late.
        void expect_long_steps() const
        {
            ASSERT_EQ(camera->phases.size(), 7u);
            constexpr std::array<std::pair<std::size_t, milliseconds>, 4> DUE{{{0, 3ms}, {1, 105ms}, {3, 920ms}, {6, 2000ms}}};
            for (auto const& [index, due] : DUE)
            {
                auto const at = camera->phases[index].second - camera->started;
                EXPECT_GE(at, due) << index;
                EXPECT_LT(at, due + 250ms) << index;
            }
        }

        static bool holds(Frame const& frame, uint32_t number)
        {
            for (std::size_t i = 0; i < frame.size; ++i)
            {
                if (frame.buffer[i] != FakePlayerOne::pixel(number, i))
                {
                    ADD_FAILURE() << "byte " << i << " of frame " << number;
                    return false;
                }
            }
            return true;
        }

        FakePlayerOne* camera{nullptr};
        std::unique_ptr<playerone::Device> device;
        std::unique_ptr<NodeMap> map;
        std::unique_ptr<playerone::Stream> stream;
        std::vector<std::vector<uint8_t>> buffers;
    };
}

TEST_F(PlayerOneStream, FramesLandInTheBuffers)
{
    for (int i = 0; i < 3; ++i)
    {
        stream->queue(buffer(payload()));
    }
    ASSERT_TRUE(start());
    for (uint32_t number = 0; number < 3; ++number)
    {
        auto frame = take(1s);
        ASSERT_TRUE(frame) << frame.error().message();
        EXPECT_EQ(frame->status, FrameStatus::complete);
        EXPECT_EQ(frame->size, WIDTH * HEIGHT);
        EXPECT_EQ(frame->block_id, number + 1);
        EXPECT_EQ(frame->pixel_format, pfnc::BayerRG8);
        EXPECT_EQ(frame->width, WIDTH);
        EXPECT_EQ(frame->height, HEIGHT);
        EXPECT_EQ(frame->device_timestamp, 0ns);
        EXPECT_TRUE(holds(*frame, number));
        EXPECT_EQ(frame->buffer.data(), buffers[number].data());
    }
    EXPECT_EQ(error_of(map->get<Integer>("Width")->set(320)), Errc::locked);
    ASSERT_TRUE(stop());
    EXPECT_EQ(camera->in_flight(), 0u);
}

TEST_F(PlayerOneStream, ReadinessFollowsArmingAndTransfers)
{
    EXPECT_EQ(polled(*stream), -1);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::max());
    stream->queue(buffer(payload()));
    stream->queue(buffer(payload()));
    auto const before = steady_clock::now();
    ASSERT_TRUE(start());
    EXPECT_EQ(polled(*stream), -1);
    EXPECT_GT(readiness(*stream).due, before);
    EXPECT_LE(readiness(*stream).due, steady_clock::now() + 30ms);

    for (uint32_t number = 0; number < 2; ++number)
    {
        auto frame = wait_arriving(1s);
        ASSERT_TRUE(frame) << frame.error().message();
        EXPECT_EQ(frame->status, FrameStatus::complete);
        EXPECT_TRUE(holds(*frame, number));
        EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
        EXPECT_EQ(polled(*stream), camera->descriptor().fd);
        EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::max());
    }
    ASSERT_TRUE(stop());
    EXPECT_EQ(polled(*stream), -1);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::max());
}

TEST_F(PlayerOneStream, AWaitStartsTheCameraOnlyOnceDue)
{
    stream->queue(buffer(payload()));
    auto const stopped = steady_clock::now();
    EXPECT_EQ(error_of(stream->wait(1s)), Errc::timeout);
    EXPECT_LT(steady_clock::now() - stopped, 100ms);

    auto const before = steady_clock::now();
    ASSERT_TRUE(start());
    std::size_t const sent = camera->requests.size();
    auto const due = readiness(*stream).due;
    auto const early = stream->wait(1s);
    if (steady_clock::now() < due)
    {
        EXPECT_EQ(error_of(early), Errc::timeout);
        EXPECT_EQ(camera->starts, 0u);
        EXPECT_EQ(camera->requests.size(), sent);
    }

    std::array<bool, 1> ready{};
    std::array const set{readiness(*stream)};
    ASSERT_TRUE(wait_any(set, ready, steady_clock::now() + 1s));
    ASSERT_TRUE(ready[0]);
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    EXPECT_EQ(camera->starts, 1u);
    EXPECT_GE(camera->started - before, 30ms);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::max());
    ASSERT_TRUE(take(1s));
}

TEST_F(PlayerOneStream, AFailedStartComesFromWait)
{
    camera->fails = [](UsbRequest const& request) { return request.request == 0xC0 and request.index == 0x00 and request.value == 0x10; };
    stream->queue(buffer(payload()));
    ASSERT_TRUE(start());
    EXPECT_EQ(error_of(take(1s)), Errc::device_error);
    camera->fails = nullptr;
    auto frame = take(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(camera->starts, 1u);
}

TEST_F(PlayerOneStream, AStopWhileArmingNeverStartsTheCamera)
{
    stream->queue(buffer(payload()));
    ASSERT_TRUE(start());
    ASSERT_TRUE(stop());
    EXPECT_EQ(camera->requests.back(), (UsbRequest{0x40, 0xA0, 0, 0, {}}));
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::max());
    EXPECT_EQ(map->get<Integer>("TLParamsLocked")->get(), 0);
    EXPECT_EQ(error_of(take(50ms)), Errc::timeout);
    EXPECT_EQ(camera->starts, 0u);
    EXPECT_EQ(camera->in_flight(), 0u);

    ASSERT_TRUE(start());
    ASSERT_TRUE(take(1s));
}

TEST_F(PlayerOneStream, FramesOfWholePacketsNeedNoZeroLengthPacket)
{
    ASSERT_TRUE(map->get<Integer>("Width")->set(1512));
    ASSERT_TRUE(map->get<Integer>("Height")->set(342));
    ASSERT_EQ((payload() + 16) % 1024, 0u);
    for (int i = 0; i < 4; ++i)
    {
        stream->queue(buffer(payload()));
    }
    ASSERT_TRUE(start());
    for (uint32_t number = 0; number < 4; ++number)
    {
        auto frame = take(1s);
        ASSERT_TRUE(frame);
        EXPECT_EQ(frame->status, FrameStatus::complete);
        EXPECT_EQ(frame->block_id, number + 1);
        EXPECT_TRUE(holds(*frame, number));
    }
}

TEST_F(PlayerOneStream, SixteenBitFramesKeepTheirSize)
{
    ASSERT_TRUE(map->get<Enumeration>("PixelFormat")->set("BayerRG16"));
    ASSERT_TRUE(map->get<Integer>("Height")->set(482));
    stream->queue(buffer(payload()));
    ASSERT_TRUE(start());
    auto frame = take(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->size, WIDTH * 482 * 2);
    EXPECT_EQ(frame->pixel_format, pfnc::BayerRG16);
    EXPECT_TRUE(holds(*frame, 0));
}

TEST_F(PlayerOneStream, FramesWithoutBufferAreDropped)
{
    ASSERT_TRUE(start());
    auto const deadline = steady_clock::now() + 5s;
    while (camera->frames_sent == 0 and steady_clock::now() < deadline)
    {
        EXPECT_EQ(error_of(take(10ms)), Errc::timeout);
    }
    ASSERT_GT(camera->frames_sent, 0u);
    stream->queue(buffer(payload()));
    auto frame = take(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_GT(frame->block_id, 1u);
    EXPECT_TRUE(holds(*frame, static_cast<uint32_t>(frame->block_id - 1)));
    EXPECT_EQ(stream->status().frames_dropped, frame->block_id - 1);
    EXPECT_EQ(stream->status().frames_complete, 1u);
}

TEST_F(PlayerOneStream, ReadingAheadNeedsQueuedBuffers)
{
    open({4 << 20});
    stream->queue(buffer(payload()));
    stream->queue(buffer(payload()));
    ASSERT_TRUE(start());
    for (uint64_t id = 1; id <= 6; ++id)
    {
        auto frame = take(1s);
        ASSERT_TRUE(frame);
        EXPECT_EQ(frame->block_id, id);
        stream->queue(frame->buffer);
    }
}

TEST_F(PlayerOneStream, AZeroTimeoutTakesOnlyWhatArrived)
{
    open({4 << 20});
    stream->queue(buffer(payload()));
    stream->queue(buffer(payload()));
    ASSERT_TRUE(start());
    ASSERT_TRUE(take(1s));
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    std::size_t const packets = (payload() + 16 + 1023) / 1024;
    camera->arrive(packets / 2);
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    camera->arrive(packets);
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->block_id, 2u);
    EXPECT_TRUE(holds(*frame, 1));
}

TEST_F(PlayerOneStream, AllocatesNothingWhileStreaming)
{
    stream->queue(buffer(payload()));
    stream->queue(buffer(payload()));
    ASSERT_TRUE(start());
    for (int i = 0; i < 2; ++i)
    {
        auto frame = take(1s);
        ASSERT_TRUE(frame);
        stream->queue(frame->buffer);
    }
    std::size_t const before = allocations();
    int complete = 0;
    for (int i = 0; i < 3; ++i)
    {
        auto frame = take(1s);
        if (frame and frame->status == FrameStatus::complete)
        {
            ++complete;
            stream->queue(frame->buffer);
        }
    }
    std::size_t const during = allocations() - before;
    EXPECT_EQ(complete, 3);
    EXPECT_EQ(during, 0u);
}

TEST_F(PlayerOneStream, SmallBuffersComeBackUnused)
{
    stream->queue(buffer(payload() - 1));
    stream->queue(buffer(payload()));
    ASSERT_TRUE(start());
    auto small = take(1s);
    ASSERT_TRUE(small);
    EXPECT_EQ(small->status, FrameStatus::too_large);
    EXPECT_EQ(small->size, 0u);
    EXPECT_EQ(small->buffer.data(), buffers[0].data());
    auto frame = take(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->buffer.data(), buffers[1].data());
}

TEST_F(PlayerOneStream, CounterGapsCountAsDrops)
{
    camera->skipped = {1, 2};
    for (int i = 0; i < 2; ++i)
    {
        stream->queue(buffer(payload()));
    }
    ASSERT_TRUE(start());
    EXPECT_EQ(take(1s)->block_id, 1u);
    auto frame = take(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->block_id, 4u);
    EXPECT_TRUE(holds(*frame, 3));
}

TEST_F(PlayerOneStream, AFailedRestartStillReturnsTheAbortedFrame)
{
    camera->bad_headers = {1};
    for (int i = 0; i < 3; ++i)
    {
        stream->queue(buffer(payload()));
    }
    ASSERT_TRUE(start());
    ASSERT_TRUE(take(1s));
    camera->fails = [](UsbRequest const& request) { return request.request == 0xA0; };
    auto bad = take(1s);
    ASSERT_TRUE(bad) << bad.error().message();
    EXPECT_EQ(bad->status, FrameStatus::aborted);
    EXPECT_EQ(bad->buffer.data(), buffers[1].data());
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::device_error);

    camera->fails = nullptr;
    ASSERT_TRUE(start());
    auto frame = take(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->buffer.data(), buffers[2].data());
}

TEST_F(PlayerOneStream, AFailedCancelKeepsTheBuffersUntilReaped)
{
    stream->queue(buffer(payload()));
    stream->queue(buffer(payload()));
    ASSERT_TRUE(start());
    ASSERT_TRUE(take(1s));
    camera->reap_error = make_error_code(Errc::device_error);
    EXPECT_EQ(error_of(stop()), Errc::device_error);
    EXPECT_EQ(error_of(start()), Errc::device_error);

    camera->reap_error = {};
    ASSERT_TRUE(start());
    auto frame = take(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->buffer.data(), buffers[1].data());
    EXPECT_TRUE(holds(*frame, 0));
}

TEST_F(PlayerOneStream, TransfersLeftByADestroyedStreamKeepTheirMemory)
{
    open({4 << 20});
    stream->queue(buffer(payload()));
    stream->queue(buffer(payload()));
    ASSERT_TRUE(start());
    ASSERT_TRUE(take(1s));
    camera->arrive(10);
    camera->fails = [](UsbRequest const& request) { return request.request == 0xC0 and request.index == 0x00 and request.value == 0x00; };
    camera->stuck = true;
    camera->reap_error = make_error_code(Errc::device_error);
    stream.reset();
    EXPECT_GT(camera->in_flight(), 0u);
    EXPECT_EQ(error_of(open_stream(*device, {64 * 1024}, 0)), Errc::not_available);

    // The camera can still write into the stream's head and tail storage after stop fails.
    camera->reap_error = {};
    camera->arrive(4 * (payload() / 1024 + 2));
    EXPECT_EQ(camera->in_flight(), 0u);
    EXPECT_EQ(error_of(open_stream(*device, {64 * 1024}, 0)), Errc::not_available);
}

TEST_F(PlayerOneStream, AStreamDestroyedWithEveryTransferReapedLeavesTheDeviceUsable)
{
    stream->queue(buffer(payload()));
    ASSERT_TRUE(start());
    ASSERT_TRUE(take(1s));
    camera->fails = [](UsbRequest const& request) { return request.request == 0xC0 and request.index == 0x00 and request.value == 0x00; };
    stream.reset();
    EXPECT_EQ(camera->in_flight(), 0u);
    camera->fails = nullptr;
    EXPECT_TRUE(open_stream(*device, {64 * 1024}, 0));
}

TEST_F(PlayerOneStream, DestroyingAClosedStreamLeavesItsReplacementAttached)
{
    ASSERT_TRUE(stream->close());
    auto replacement = open_stream(*device, {64 * 1024}, 0);
    ASSERT_TRUE(replacement);
    stream = std::move(*replacement);
    stream->queue(buffer(payload()));
    EXPECT_TRUE(start());
}

TEST_F(PlayerOneStream, AFailedArmTurnsTheStreamOffAgain)
{
    camera->fails = [](UsbRequest const& request) { return request.request == 0xB0 and request.index == 0 and request.value == 0x04; };
    stream->queue(buffer(payload()));
    EXPECT_EQ(error_of(start()), Errc::device_error);
    EXPECT_EQ(camera->requests.back(), (UsbRequest{0x40, 0xA0, 0, 0, {}}));

    camera->fails = nullptr;
    ASSERT_TRUE(start());
    EXPECT_TRUE(take(1s));
}

TEST_F(PlayerOneStream, MalformedFramesAbortAndRestart)
{
    camera->bad_headers = {1};
    for (int i = 0; i < 6; ++i)
    {
        stream->queue(buffer(payload()));
    }
    ASSERT_TRUE(start());
    auto first = take(1s);
    ASSERT_TRUE(first);
    EXPECT_EQ(first->status, FrameStatus::complete);
    auto bad = take(1s);
    ASSERT_TRUE(bad);
    EXPECT_EQ(bad->status, FrameStatus::aborted);
    EXPECT_EQ(bad->buffer.data(), buffers[1].data());
    auto after = take(1s);
    ASSERT_TRUE(after);
    EXPECT_EQ(after->status, FrameStatus::complete);
    EXPECT_EQ(bad->block_id, 2u);
    EXPECT_EQ(after->block_id, 3u);
    EXPECT_TRUE(holds(*after, 0));
    EXPECT_EQ(camera->starts, 2u);
    EXPECT_EQ(camera->resets, 0u);

    camera->bad_trailers = {1};
    camera->bad_headers.clear();
    EXPECT_EQ(take(1s)->status, FrameStatus::aborted);
    EXPECT_EQ(take(1s)->status, FrameStatus::complete);
    EXPECT_EQ(camera->starts, 3u);
    StreamStatus const status = stream->status();
    EXPECT_EQ(status.frames_complete, 3u);
    EXPECT_EQ(status.frames_incomplete, 2u);
    EXPECT_EQ(status.frames_dropped, 0u);
}

TEST_F(PlayerOneStream, TruncatedFramesResetTheEndpoint)
{
    camera->truncated = {1};
    for (int i = 0; i < 4; ++i)
    {
        stream->queue(buffer(payload()));
    }
    ASSERT_TRUE(start());
    EXPECT_EQ(take(1s)->status, FrameStatus::complete);
    EXPECT_EQ(take(1s)->status, FrameStatus::aborted);
    EXPECT_EQ(camera->resets, 1u);
    auto frame = take(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_TRUE(holds(*frame, 0));
}

TEST_F(PlayerOneStream, BuffersStayQueuedAcrossAStop)
{
    for (int i = 0; i < 3; ++i)
    {
        stream->queue(buffer(payload()));
    }
    ASSERT_TRUE(start());
    ASSERT_TRUE(take(1s));
    ASSERT_TRUE(stop());
    EXPECT_EQ(error_of(take(10ms)), Errc::timeout);
    EXPECT_EQ(map->get<Integer>("TLParamsLocked")->get(), 0);

    ASSERT_TRUE(start());
    auto frame = take(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->buffer.data(), buffers[1].data());
    EXPECT_EQ(frame->block_id, 2u);
    EXPECT_TRUE(holds(*frame, 0));
    EXPECT_TRUE(take(1s));
}

TEST_F(PlayerOneStream, SingleFrameStopsAfterOne)
{
    ASSERT_TRUE(map->get<Enumeration>("AcquisitionMode")->set("SingleFrame"));
    stream->queue(buffer(payload()));
    stream->queue(buffer(payload()));
    ASSERT_TRUE(start());
    ASSERT_TRUE(take(1s));
    EXPECT_EQ(map->get<Integer>("TLParamsLocked")->get(), 0);
    EXPECT_EQ(camera->in_flight(), 0u);
    EXPECT_EQ(error_of(take(10ms)), Errc::timeout);
}

TEST_F(PlayerOneStream, LongExposuresAreTimedInsideWait)
{
    ASSERT_TRUE(map->get<Float>("ExposureTime")->set(2'000'000.0));
    ASSERT_TRUE(map->get<Enumeration>("AcquisitionMode")->set("SingleFrame"));
    stream->queue(buffer(payload()));
    ASSERT_TRUE(start());
    auto frame = take(5s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_TRUE(holds(*frame, 0));

    std::vector<uint8_t> values;
    for (auto const& [value, when] : camera->phases)
    {
        values.push_back(value);
    }
    EXPECT_EQ(values, (std::vector<uint8_t>{0x01, 0x03, 0x07, 0x03, 0x01, 0x09, 0x00}));
    expect_long_steps();
}

TEST_F(PlayerOneStream, LongExposuresAreTimedThroughReadiness)
{
    ASSERT_TRUE(map->get<Float>("ExposureTime")->set(2'000'000.0));
    ASSERT_TRUE(map->get<Enumeration>("AcquisitionMode")->set("SingleFrame"));
    stream->queue(buffer(payload()));
    ASSERT_TRUE(start());
    auto frame = wait_arriving(5s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_TRUE(holds(*frame, 0));

    expect_long_steps();
    EXPECT_EQ(polled(*stream), -1);
}

TEST_F(PlayerOneStream, AFailedLongExposureStepRunsAgain)
{
    ASSERT_TRUE(map->get<Float>("ExposureTime")->set(2'000'000.0));
    ASSERT_TRUE(map->get<Enumeration>("AcquisitionMode")->set("SingleFrame"));
    stream->queue(buffer(payload()));
    ASSERT_TRUE(start());
    EXPECT_EQ(error_of(take(50ms)), Errc::timeout);
    camera->fails = [](UsbRequest const& request) { return request.request == 0xC0 and request.index == 0x06 and request.value == 0x03; };
    EXPECT_EQ(error_of(take(1s)), Errc::device_error);
    camera->fails = nullptr;
    auto frame = take(5s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);

    std::vector<uint8_t> values;
    for (auto const& [value, when] : camera->phases)
    {
        values.push_back(value);
    }
    EXPECT_EQ(values, (std::vector<uint8_t>{0x01, 0x03, 0x07, 0x03, 0x01, 0x09, 0x00}));
}

TEST_F(PlayerOneStream, StoppingALongExposureHaltsEvenWhenTheSensorDoesNotWake)
{
    ASSERT_TRUE(map->get<Float>("ExposureTime")->set(3'000'000.0));
    stream->queue(buffer(payload()));
    ASSERT_TRUE(start());
    EXPECT_EQ(error_of(take(200ms)), Errc::timeout);
    camera->fails = [](UsbRequest const& request) { return request.request == 0xC0 and request.index == 0x06 and request.value == 0x09; };
    EXPECT_EQ(error_of(stop()), Errc::device_error);
    EXPECT_EQ(camera->in_flight(), 0u);
    EXPECT_EQ(camera->requests.back(), (UsbRequest{0x40, 0xA0, 0, 0, {}}));
}

TEST_F(PlayerOneStream, StoppingALongExposureWakesTheSensorFirst)
{
    ASSERT_TRUE(map->get<Float>("ExposureTime")->set(3'000'000.0));
    stream->queue(buffer(payload()));
    ASSERT_TRUE(start());
    EXPECT_EQ(error_of(take(1s)), Errc::timeout);
    ASSERT_TRUE(stop());
    std::vector<uint8_t> values;
    for (auto const& [value, when] : camera->phases)
    {
        values.push_back(value);
    }
    EXPECT_EQ(values, (std::vector<uint8_t>{0x01, 0x03, 0x07, 0x03, 0x01, 0x09, 0x00}));
    EXPECT_EQ(camera->in_flight(), 0u);
    EXPECT_EQ(camera->requests.back(), (UsbRequest{0x40, 0xA0, 0, 0, {}}));
}

TEST_F(PlayerOneStream, InFlightBytesStayUnderTheOption)
{
    open({16 * 1024});
    stream->queue(buffer(payload()));
    ASSERT_TRUE(start());
    auto frame = take(1s);
    ASSERT_TRUE(frame);
    EXPECT_TRUE(holds(*frame, 0));
    EXPECT_GT(camera->peak_bytes, 8u * 1024);
    EXPECT_LE(camera->peak_bytes, 16u * 1024);
}

TEST_F(PlayerOneStream, InFlightDefaultsToTwoFramesWithinHalfTheUsbfsBudget)
{
    for (std::size_t limit : {std::size_t{0}, std::size_t{512} << 10})
    {
        stream.reset();
        auto opened = open_stream(*device, {}, limit);
        ASSERT_TRUE(opened);
        stream = std::move(*opened);
        camera->peak_bytes = 0;
        for (int i = 0; i < 4; ++i)
        {
            stream->queue(buffer(payload()));
        }
        ASSERT_TRUE(start());
        for (int i = 0; i < 4; ++i)
        {
            ASSERT_TRUE(take(1s));
        }
        ASSERT_TRUE(stop());
        std::size_t maximum = 2 * (payload() + 16);
        if (limit != 0)
        {
            maximum = limit / 2;
        }
        EXPECT_GT(camera->peak_bytes, maximum / 2) << limit;
        EXPECT_LE(camera->peak_bytes, maximum) << limit;
    }
}

TEST_F(PlayerOneStream, OptionsOutsideTheirRangeFail)
{
    stream.reset();
    EXPECT_EQ(error_of(open_stream(*device, {4 << 20}, 4 << 20)), std::errc::not_enough_memory);
    EXPECT_TRUE(open_stream(*device, {4 << 20}, 16 << 20));
    EXPECT_EQ(error_of(open_stream(*device, {8 * 1024}, 0)), Errc::out_of_range);
}

TEST_F(PlayerOneStream, AcquisitionNeedsAStream)
{
    stream.reset();
    EXPECT_EQ(error_of(start()), Errc::not_available);
}
