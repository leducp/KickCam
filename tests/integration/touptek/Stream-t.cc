#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <memory>
#include <ranges>
#include <vector>

#include "common/FakeTouptek.h"
#include "common/allocations.h"
#include "common/helpers.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/Readiness.h"
#include "kickcam/genapi/NodeMap.h"
#include "touptek/CameraDevice.h"
#include "finish.h"

using namespace kickcam;
using namespace kickcam::genapi;
using namespace kickcam::touptek;

static_assert(Waitable<touptek::Stream>);

namespace
{
    constexpr uint32_t WIDTH = 640;
    constexpr uint32_t HEIGHT = 480;

    UsbRequest const BEGIN{0x40, 0x25, 0, 0, {}};
    UsbRequest const ARM{0xC0, 0x26, 1, 0x3009, {0}};
    UsbRequest const NO_FRAME{0xC0, 0x0B, 0, 0x0A00, {0}};
    UsbRequest const STOPPED{0x40, 0x01, 0, 0x000F, {}};
    UsbRequest const END_STOP{0xC0, 0x17, 0, 0, {0, 0}};

    class TouptekStream : public testing::Test
    {
    protected:
        void SetUp() override
        {
            auto owned = std::make_unique<FakeTouptek>();
            camera = owned.get();
            auto opened = tools::finish(open_device(std::move(owned), ALTAIR_178C3, "TP", "ALTAIR178C3"));
            ASSERT_TRUE(opened);
            device = std::move(*opened);
            auto xml = device->xml();
            ASSERT_TRUE(xml);
            auto parsed = NodeMap::parse(*xml, *device);
            ASSERT_TRUE(parsed) << parsed.error().message();
            map = std::make_unique<NodeMap>(std::move(*parsed));
            window(WIDTH, HEIGHT);
            open({64 * 1024});
        }

        void TearDown() override
        {
            stream.reset();
        }

        void window(int64_t width, int64_t height)
        {
            ASSERT_TRUE(map->get<Integer>("Width")->set(width));
            ASSERT_TRUE(map->get<Integer>("Height")->set(height));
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

        void queue(int count)
        {
            for (int i = 0; i < count; ++i)
            {
                stream->queue(buffer(payload()));
            }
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

        void settle()
        {
            std::array<bool, 1> ready{};
            while (readiness(*stream).due != steady_clock::time_point::max())
            {
                std::array const set{readiness(*stream)};
                ASSERT_TRUE(wait_any(set, ready, set[0].due));
                ASSERT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
            }
        }

        std::size_t sent(UsbRequest const& request, std::size_t from = 0)
        {
            auto const found = std::find(camera->requests.begin() + static_cast<std::ptrdiff_t>(from), camera->requests.end(), request);
            return static_cast<std::size_t>(found - camera->requests.begin());
        }

        nanoseconds gap(std::size_t index)
        {
            return camera->requests.at(index).at - camera->requests.at(index - 1).at;
        }

        static bool holds(Frame const& frame, uint32_t number)
        {
            for (std::size_t i = 0; i < frame.size; ++i)
            {
                if (frame.buffer[i] != FakeTouptek::pixel(number, i))
                {
                    ADD_FAILURE() << "byte " << i << " of frame " << number;
                    return false;
                }
            }
            return true;
        }

        void expect_frame(uint32_t number, uint64_t block_id)
        {
            auto frame = take(5s);
            ASSERT_TRUE(frame) << frame.error().message();
            stream->queue(frame->buffer);
            EXPECT_TRUE(holds(*frame, number));
            EXPECT_EQ(frame->block_id, block_id);
        }

        FakeTouptek* camera{nullptr};
        std::unique_ptr<touptek::Device> device;
        std::unique_ptr<NodeMap> map;
        std::unique_ptr<touptek::Stream> stream;
        std::vector<std::vector<uint8_t>> buffers;
    };
}

TEST_F(TouptekStream, FramesLandInTheBuffers)
{
    queue(3);
    ASSERT_TRUE(start());
    for (uint32_t number = 0; number < 3; ++number)
    {
        auto frame = take(5s);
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
    EXPECT_EQ(camera->controller(0x0A00), 0xffff);
    EXPECT_EQ(error_of(map->get<Integer>("Width")->set(320)), Errc::locked);
    ASSERT_TRUE(stop());
    EXPECT_EQ(camera->controller(0x0A00), 0);
    settle();
    EXPECT_EQ(camera->in_flight(), 0u);
}

TEST_F(TouptekStream, PayloadsOfEverySizeArePlaced)
{
    for (auto [width, height] : std::array<std::array<int64_t, 2>, 3>{{{80, 2}, {80, 3}, {160, 10}}})
    {
        window(width, height);
        queue(2);
        ASSERT_TRUE(start());
        for (uint32_t number = 0; number < 2; ++number)
        {
            auto frame = take(5s);
            ASSERT_TRUE(frame) << frame.error().message();
            EXPECT_EQ(frame->size, static_cast<std::size_t>(width * height));
            EXPECT_TRUE(holds(*frame, number)) << width << "x" << height;
        }
        ASSERT_TRUE(stop());
    }
}

TEST_F(TouptekStream, SixteenBitAndBinnedFramesKeepTheirSize)
{
    ASSERT_TRUE(map->get<Enumeration>("PixelFormat")->set("BayerRG16"));
    ASSERT_TRUE(map->get<Integer>("BinningHorizontal")->set(2));
    window(400, 40);
    queue(2);
    ASSERT_TRUE(start());
    auto frame = take(5s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->size, 400u * 40 * 2);
    EXPECT_EQ(frame->pixel_format, pfnc::BayerRG16);
    EXPECT_TRUE(holds(*frame, 0));
}

TEST_F(TouptekStream, ReadinessFollowsTheTransfers)
{
    EXPECT_EQ(polled(*stream), -1);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::max());
    queue(2);
    auto const before = steady_clock::now();
    ASSERT_TRUE(start());
    EXPECT_EQ(polled(*stream), -1);
    EXPECT_GE(readiness(*stream).due, before + 100ms);
    EXPECT_LE(readiness(*stream).due, steady_clock::now() + 100ms);
    for (uint32_t number = 0; number < 2; ++number)
    {
        auto frame = wait_arriving(5s);
        ASSERT_TRUE(frame) << frame.error().message();
        EXPECT_EQ(frame->status, FrameStatus::complete);
        EXPECT_TRUE(holds(*frame, number));
        EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
        EXPECT_EQ(polled(*stream), camera->descriptor().fd);
        EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::max());
    }
    ASSERT_TRUE(stop());
    EXPECT_EQ(polled(*stream), -1);
    EXPECT_LE(readiness(*stream).due, steady_clock::now() + 100ms);
    settle();
    EXPECT_EQ(polled(*stream), -1);
}

TEST_F(TouptekStream, StaleDataAfterAStartIsDiscarded)
{
    camera->stale = {4, 262'148, 30'340, 4};
    queue(2);
    ASSERT_TRUE(start());
    expect_frame(0, 1);
    expect_frame(1, 2);
}

TEST_F(TouptekStream, TheStreamGetsBackInStepWithoutCancelling)
{
    camera->truncated = {2};
    camera->extra = {{6, 100}};
    queue(4);
    ASSERT_TRUE(start());
    settle();
    uint32_t const discards = camera->discards;
    expect_frame(0, 1);
    expect_frame(1, 2);
    // Truncating frame 2 puts frame 3 in its slot. Both count as lost.
    expect_frame(4, 5);
    expect_frame(5, 6);
    // 100 bytes come before frame 6: they and frame 6 count as lost.
    expect_frame(7, 9);
    expect_frame(8, 10);
    EXPECT_EQ(camera->discards, discards);
    StreamStatus const status = stream->status();
    EXPECT_EQ(status.frames_complete, 6u);
    EXPECT_EQ(status.frames_incomplete, 2u); // the buffers discarded to get back in step
    EXPECT_EQ(status.frames_dropped, 0u);
}

TEST_F(TouptekStream, AFailedTransferFailsOneWait)
{
    camera->stalled = {1};
    queue(4);
    ASSERT_TRUE(start());
    expect_frame(0, 1);
    EXPECT_EQ(error_of(take(5s)), Errc::device_error);
    expect_frame(3, 4);
}

TEST_F(TouptekStream, UnplugFailsWithDeviceLost)
{
    queue(2);
    ASSERT_TRUE(start());
    ASSERT_TRUE(take(5s));
    camera->unplugged = true;
    EXPECT_EQ(error_of(take(100ms)), Errc::device_lost);
    EXPECT_EQ(error_of(stop()), Errc::device_lost);
}

TEST_F(TouptekStream, FramesWithoutBufferAreDropped)
{
    ASSERT_TRUE(start());
    settle();
    camera->arrive(3 * 301);
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    queue(1);
    auto frame = take(5s);
    ASSERT_TRUE(frame);
    EXPECT_GT(frame->block_id, 1u);
    EXPECT_TRUE(holds(*frame, static_cast<uint32_t>(frame->block_id - 1)));
    EXPECT_EQ(stream->status().frames_dropped, frame->block_id - 1);
}

TEST_F(TouptekStream, AllocatesNothingWhileStreaming)
{
    queue(2);
    ASSERT_TRUE(start());
    for (int i = 0; i < 2; ++i)
    {
        auto frame = take(5s);
        ASSERT_TRUE(frame);
        stream->queue(frame->buffer);
    }
    std::size_t const before = allocations();
    int complete = 0;
    for (int i = 0; i < 3; ++i)
    {
        auto frame = take(5s);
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

TEST_F(TouptekStream, AllocatesNothingInWaitThroughTheStartSequence)
{
    // A first acquisition sizes the fake's storage.
    queue(1);
    ASSERT_TRUE(start());
    ASSERT_TRUE(take(5s));
    open({64 * 1024});

    queue(1);
    camera->requests.reserve(camera->requests.size() + 256);
    ASSERT_TRUE(start());
    std::size_t const recorded = camera->requests.size();
    std::size_t const before = allocations();
    auto frame = take(5s);
    std::size_t const during = allocations() - before;
    ASSERT_TRUE(frame);
    // The fake copies the data of each request it records.
    auto const copies = std::ranges::count_if(camera->requests | std::views::drop(recorded),
                                              [](UsbRequest const& request) { return not request.data.empty(); });
    EXPECT_EQ(during, static_cast<std::size_t>(copies));
}

TEST_F(TouptekStream, SmallBuffersComeBackUnused)
{
    stream->queue(buffer(payload() - 1));
    stream->queue(buffer(payload()));
    ASSERT_TRUE(start());
    auto small = take(5s);
    ASSERT_TRUE(small);
    EXPECT_EQ(small->status, FrameStatus::too_large);
    EXPECT_EQ(small->size, 0u);
    EXPECT_EQ(small->buffer.data(), buffers[0].data());
    auto frame = take(5s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->buffer.data(), buffers[1].data());
}

TEST_F(TouptekStream, TransfersLeftByADestroyedStreamKeepTheirMemory)
{
    window(80, 2);
    queue(16);
    ASSERT_TRUE(start());
    ASSERT_TRUE(take(5s));
    camera->fails = [](UsbRequest const& request) { return request.request == 0x0B and request.index == 0x0A00 and request.value == 0; };
    camera->stuck = true;
    camera->reap_error = make_error_code(Errc::device_error);
    stream.reset();
    EXPECT_GT(camera->in_flight(), 0u);
    EXPECT_EQ(error_of(open_stream(*device, {64 * 1024}, 0)), Errc::not_available);

    camera->reap_error = {};
    camera->arrive(64);
    EXPECT_EQ(camera->in_flight(), 0u);
    EXPECT_EQ(error_of(open_stream(*device, {64 * 1024}, 0)), Errc::not_available);
}

TEST_F(TouptekStream, SingleFrameEndsTheAcquisition)
{
    ASSERT_TRUE(map->get<Enumeration>("AcquisitionMode")->set("SingleFrame"));
    queue(2);
    for (uint32_t round = 1; round <= 2; ++round)
    {
        ASSERT_TRUE(start());
        auto frame = take(5s);
        ASSERT_TRUE(frame);
        EXPECT_EQ(camera->controller(0x0A00), 1);
        EXPECT_TRUE(holds(*frame, 0));
        EXPECT_EQ(frame->block_id, round);
        stream->queue(frame->buffer);
        EXPECT_EQ(map->get<Integer>("TLParamsLocked")->get(), 0);
        EXPECT_EQ(error_of(take(10ms)), Errc::timeout);
        EXPECT_EQ(camera->frames_sent, round);
    }
    camera->requests.clear();
    ASSERT_TRUE(stop());
    settle();
    EXPECT_EQ(camera->requests.back().request, 0x17);
}

TEST_F(TouptekStream, ALostSingleFrameEndsTheAcquisitionToo)
{
    ASSERT_TRUE(map->get<Enumeration>("AcquisitionMode")->set("SingleFrame"));
    camera->truncated = {0};
    queue(2);
    ASSERT_TRUE(start());
    auto const deadline = steady_clock::now() + 2s;
    while (map->get<Integer>("TLParamsLocked")->get() != 0 and steady_clock::now() < deadline)
    {
        EXPECT_EQ(error_of(take(50ms)), Errc::timeout);
    }
    EXPECT_EQ(map->get<Integer>("TLParamsLocked")->get(), 0);
    EXPECT_EQ(polled(*stream), -1);
    camera->truncated.clear();
    ASSERT_TRUE(start());
    auto frame = take(5s);
    ASSERT_TRUE(frame);
    EXPECT_TRUE(holds(*frame, 0));
}

TEST_F(TouptekStream, EveryTriggerSendsOneFrame)
{
    ASSERT_TRUE(map->get<Enumeration>("TriggerMode")->set("On"));
    queue(2);
    ASSERT_TRUE(start());
    EXPECT_EQ(error_of(map->get<Command>("TriggerSoftware")->execute()), Errc::busy);
    settle();
    uint32_t const discards = camera->discards;
    EXPECT_EQ(error_of(take(20ms)), Errc::timeout);
    for (uint32_t number = 0; number < 3; ++number)
    {
        ASSERT_TRUE(map->get<Command>("TriggerSoftware")->execute());
        auto frame = take(5s);
        ASSERT_TRUE(frame) << frame.error().message();
        EXPECT_TRUE(holds(*frame, number));
        EXPECT_EQ(frame->block_id, number + 1);
        stream->queue(frame->buffer);
    }
    EXPECT_EQ(camera->discards, discards);
}

TEST_F(TouptekStream, ATriggerPlansAgainAfterTheStreamLostStep)
{
    ASSERT_TRUE(map->get<Enumeration>("TriggerMode")->set("On"));
    camera->truncated = {0};
    queue(2);
    ASSERT_TRUE(start());
    settle();
    ASSERT_TRUE(map->get<Command>("TriggerSoftware")->execute());
    EXPECT_EQ(error_of(take(50ms)), Errc::timeout);
    // The camera sends only during a wait: the lost frame must end before the next trigger.
    auto const deadline = steady_clock::now() + 1s;
    while (camera->sending() and steady_clock::now() < deadline)
    {
        EXPECT_EQ(error_of(take(10ms)), Errc::timeout);
    }
    ASSERT_FALSE(camera->sending());
    ASSERT_TRUE(map->get<Command>("TriggerSoftware")->execute());
    auto frame = take(5s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_TRUE(holds(*frame, 1));
}

TEST_F(TouptekStream, BuffersStayQueuedAcrossAStop)
{
    queue(3);
    ASSERT_TRUE(start());
    auto first = take(5s);
    ASSERT_TRUE(first);
    ASSERT_TRUE(stop());
    std::size_t const stopping = camera->requests.size();
    ASSERT_TRUE(start());
    EXPECT_EQ(map->get<Integer>("TLParamsLocked")->get(), 1);
    for (uint32_t number = 0; number < 2; ++number)
    {
        auto frame = take(5s);
        ASSERT_TRUE(frame);
        EXPECT_TRUE(holds(*frame, number));
        EXPECT_NE(frame->buffer.data(), first->buffer.data());
    }
    EXPECT_LT(sent(END_STOP, stopping), sent(BEGIN, stopping));
}

TEST_F(TouptekStream, AStartSendsItsStepsOnceDue)
{
    queue(2);
    std::size_t const opened = camera->requests.size();
    ASSERT_TRUE(start());
    ASSERT_EQ(camera->requests.size(), opened + 1);
    EXPECT_EQ(camera->requests.back(), BEGIN);
    auto frame = take(5s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_TRUE(holds(*frame, 0));

    std::size_t const begin = sent(BEGIN, opened);
    EXPECT_EQ(camera->requests.at(begin + 1), ARM);
    EXPECT_GE(gap(begin + 1), 100ms);
    EXPECT_GE(gap(begin + 2), 100ms);
    EXPECT_GE(gap(begin + 2 + ALTAIR_178C3.init_pause), 6ms);
    EXPECT_GE(gap(begin + 2 + ALTAIR_178C3.init.size()), 6ms);
    std::size_t const armed = sent(NO_FRAME, begin);
    EXPECT_GE(gap(armed), 26ms);
    std::size_t const run = sent({0x40, 0x01, 3, 0x000F, {}}, armed);
    ASSERT_EQ(camera->requests.at(run + 2), (UsbRequest{0xC0, 0x0B, 0xffff, 0x0A00, {0}}));
    EXPECT_GE(gap(run + 1), 20ms);
}

TEST_F(TouptekStream, AWaitSendsOnlyTheStepsDue)
{
    queue(2);
    auto const stopped = steady_clock::now();
    EXPECT_EQ(error_of(stream->wait(1s)), Errc::timeout);
    EXPECT_LT(steady_clock::now() - stopped, 100ms);

    ASSERT_TRUE(start());
    std::size_t const begin = camera->requests.size() - 1;
    auto const stepping = steady_clock::now();
    EXPECT_EQ(error_of(stream->wait(1s)), Errc::timeout);
    EXPECT_LT(steady_clock::now() - stepping, 100ms);
    EXPECT_EQ(camera->requests.size(), begin + 1);

    std::array<bool, 1> ready{};
    std::array set{readiness(*stream)};
    ASSERT_TRUE(wait_any(set, ready, set[0].due));
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    ASSERT_EQ(camera->requests.size(), begin + 2);
    EXPECT_EQ(camera->requests.back(), ARM);
    EXPECT_GE(readiness(*stream).due, camera->requests.back().at + 100ms);

    set = {readiness(*stream)};
    ASSERT_TRUE(wait_any(set, ready, set[0].due));
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    EXPECT_EQ(camera->requests.size(), begin + 2 + ALTAIR_178C3.init_pause);
    settle();
    EXPECT_EQ(camera->controller(0x0A00), 0xffff);
}

TEST_F(TouptekStream, AFailedStepFailsWaitAndStops)
{
    camera->fails = [](UsbRequest const& request) { return request.request == 0x26 and request.index == 0x3101; };
    queue(2);
    ASSERT_TRUE(start());
    EXPECT_EQ(error_of(take(5s)), Errc::device_error);
    EXPECT_EQ(map->get<Integer>("TLParamsLocked")->get(), 0);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::max());
    std::vector<UsbRequest> const stopped(camera->requests.end() - 5, camera->requests.end());
    EXPECT_EQ(stopped, (std::vector{NO_FRAME, NO_FRAME, ARM, STOPPED, END_STOP}));
    EXPECT_EQ(error_of(take(10ms)), Errc::timeout);

    camera->fails = nullptr;
    ASSERT_TRUE(start());
    auto frame = take(5s);
    ASSERT_TRUE(frame);
    EXPECT_TRUE(holds(*frame, 0));
}

TEST_F(TouptekStream, AStopDuringAStartHaltsAtOnce)
{
    queue(2);
    ASSERT_TRUE(start());
    EXPECT_EQ(error_of(take(150ms)), Errc::timeout);
    std::size_t const before = camera->requests.size();
    ASSERT_TRUE(stop());
    EXPECT_EQ(map->get<Integer>("TLParamsLocked")->get(), 0);
    std::vector<UsbRequest> const halted(camera->requests.begin() + static_cast<std::ptrdiff_t>(before), camera->requests.end());
    EXPECT_EQ(halted, (std::vector{NO_FRAME, NO_FRAME, ARM}));
    EXPECT_LE(readiness(*stream).due, steady_clock::now() + 100ms);
    settle();
    ASSERT_EQ(camera->requests.size(), before + 5);
    EXPECT_EQ(camera->requests.back(), END_STOP);
    EXPECT_GE(gap(before + 3), 100ms);
    EXPECT_EQ(camera->frames_sent, 0u);

    ASSERT_TRUE(start());
    auto frame = take(5s);
    ASSERT_TRUE(frame);
    EXPECT_TRUE(holds(*frame, 0));
}

TEST_F(TouptekStream, CloseEndsAStopAtOnce)
{
    queue(2);
    ASSERT_TRUE(start());
    ASSERT_TRUE(take(5s));
    ASSERT_TRUE(stop());
    EXPECT_GT(camera->in_flight(), 0u);
    ASSERT_TRUE(stream->close());
    EXPECT_EQ(camera->requests.back(), END_STOP);
    EXPECT_EQ(camera->in_flight(), 0u);
}

TEST_F(TouptekStream, DestroyingAClosedStreamLeavesItsReplacementAttached)
{
    ASSERT_TRUE(stream->close());
    auto replacement = open_stream(*device, {64 * 1024}, 0);
    ASSERT_TRUE(replacement);
    stream = std::move(*replacement);
    queue(1);
    EXPECT_TRUE(start());
}

TEST_F(TouptekStream, InFlightBytesStayUnderTheOption)
{
    queue(8);
    ASSERT_TRUE(start());
    for (int i = 0; i < 6; ++i)
    {
        auto frame = take(5s);
        ASSERT_TRUE(frame);
        stream->queue(frame->buffer);
    }
    EXPECT_LE(camera->peak_bytes, 64u * 1024);
}

TEST_F(TouptekStream, InFlightDefaultsToTwoFramesWithinHalfTheUsbfsBudget)
{
    stream.reset();
    auto opened = open_stream(*device, {}, 0);
    ASSERT_TRUE(opened);
    stream = std::move(*opened);
    queue(4);
    ASSERT_TRUE(start());
    for (int i = 0; i < 4; ++i)
    {
        ASSERT_TRUE(take(5s));
    }
    EXPECT_LE(camera->peak_bytes, 2 * (payload() + 1024));
    EXPECT_GT(camera->peak_bytes, payload() + 1024);
    ASSERT_TRUE(stop());

    stream.reset();
    opened = open_stream(*device, {}, 256 * 1024);
    ASSERT_TRUE(opened);
    stream = std::move(*opened);
    camera->peak_bytes = 0;
    queue(4);
    ASSERT_TRUE(start());
    ASSERT_TRUE(take(5s));
    EXPECT_LE(camera->peak_bytes, 128u * 1024);
}

TEST_F(TouptekStream, OptionsOutsideTheirRangeFail)
{
    stream.reset();
    EXPECT_EQ(error_of(open_stream(*device, {1024}, 0)), Errc::out_of_range);
    EXPECT_EQ(error_of(open_stream(*device, {16 << 20}, 16 << 20)), std::errc::not_enough_memory);
}

TEST_F(TouptekStream, AcquisitionNeedsAStream)
{
    stream.reset();
    EXPECT_EQ(error_of(start()), Errc::not_available);
    ASSERT_TRUE(stop());
}
