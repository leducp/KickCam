#include <gtest/gtest.h>

#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstdarg>
#include <ctime>
#include <deque>
#include <format>
#include <memory>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include "common/helpers.h"
#include "kickcam/Acquisition.h"
#include "kickcam/FrameBuffer.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/camera.h"
#include "kickcam/genapi/NodeMap.h"
#include "uvc/helpers.h"
#include "uvc/Registers.h"
#include "uvc/v4l2/Node.h"
#include "uvc/v4l2/Stream.h"
#include "uvc/v4l2/FakeDriver.h"

using namespace kickcam;
using namespace kickcam::uvc;

static_assert(Waitable<uvc::Stream>);

namespace
{
    constexpr uint32_t SIZE = v4l2::FAKE_SIZE;
    constexpr uint32_t TEGRA_GAIN = 0x009A2009;
    constexpr uint32_t TEGRA_EXPOSURE = 0x009A200A;
    constexpr uint32_t TEGRA_FRAME_RATE = 0x009A200B;

    class UvcNodeStream : public testing::Test
    {
    protected:
        void SetUp() override
        {
            v4l2::fake_driver = &fake;
        }

        void TearDown() override
        {
            stream.reset();
            node.reset();
            v4l2::fake_driver = nullptr;
        }

        void open(CaptureMode mode, Model model = {}, std::vector<uint32_t> ids = {}, v4l2::Driver driver = v4l2::Driver::other)
        {
            node = std::make_unique<v4l2::Node>(fake.fd, std::move(model), std::move(ids), driver);
            auto opened = v4l2::open_stream(*node, mode);
            ASSERT_TRUE(opened);
            stream = std::move(*opened);
        }

        void open_tegra()
        {
            open(CaptureMode::zero_copy, tegra_head(), {TEGRA_GAIN, TEGRA_EXPOSURE, TEGRA_FRAME_RATE}, v4l2::Driver::tegra);
            parse();
        }

        // YUYV in the fake driver's size and one other.
        void open_sizes(CaptureMode mode)
        {
            Model model;
            model.formats.push_back({pfnc::YCbCr601_422_8, YUYV, {{v4l2::FAKE_WIDTH, v4l2::FAKE_HEIGHT, {}}, {32, 8, {}}}});
            open(mode, std::move(model));
            parse();
        }

        void parse()
        {
            auto parsed = genapi::NodeMap::parse(node->xml().value(), *node);
            ASSERT_TRUE(parsed) << parsed.error().message();
            features.emplace(std::move(*parsed));
        }

        result<void> command(std::string_view name)
        {
            std::array<uint8_t, 4> const one{1, 0, 0, 0};
            return node->write(node->registers().address(name), one);
        }

        std::span<uint8_t> buffer()
        {
            buffers.emplace_back(SIZE, 0xEE);
            return buffers.back();
        }

        std::span<uint8_t> unaligned()
        {
            buffers.emplace_back(SIZE + 8, 0xEE);
            return std::span{buffers.back()}.subspan(8);
        }

        v4l2::FakeDriver fake;
        std::deque<FrameBuffer> buffers;
        std::unique_ptr<v4l2::Node> node;
        std::unique_ptr<uvc::Stream> stream;
        std::optional<genapi::NodeMap> features;
    };
}

TEST_F(UvcNodeStream, CopiesFromMoreDriverBuffersThanAskedFor)
{
    fake.mmap_granted = 8;
    open(CaptureMode::copy);
    stream->queue(buffer());
    ASSERT_TRUE(command("AcquisitionStart"));
    fake.capture();
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->buffer.data(), buffers[0].data());
    EXPECT_EQ(frame->buffer[SIZE - 1], 0);
}

TEST_F(UvcNodeStream, CaptureTimestampFollowsTheDriverFlags)
{
    open(CaptureMode::zero_copy);
    stream->queue(buffer());
    ASSERT_TRUE(command("AcquisitionStart"));

    struct Case
    {
        uint32_t flags;
        CaptureEvent event;
    };
    for (Case const& with : {Case{V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC | V4L2_BUF_FLAG_TSTAMP_SRC_SOE, CaptureEvent::start_of_exposure},
                             Case{V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC | V4L2_BUF_FLAG_TSTAMP_SRC_EOF, CaptureEvent::end_of_frame}})
    {
        fake.timestamp_flags = with.flags;
        steady_clock::time_point const before = steady_clock::now();
        fake.capture();
        auto frame = stream->wait(0ns);
        ASSERT_TRUE(frame) << frame.error().message();
        EXPECT_EQ(frame->capture_event, with.event);
        EXPECT_GE(frame->capture_timestamp, floor<microseconds>(before));
        EXPECT_LE(frame->capture_timestamp, frame->host_timestamp);
        EXPECT_EQ(frame->device_timestamp, 0ns);
        stream->queue(frame->buffer);
    }
}

TEST_F(UvcNodeStream, CopiesAFrameWithoutAMonotonicTimestamp)
{
    fake.timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_UNKNOWN;
    open(CaptureMode::copy);
    stream->queue(buffer());
    ASSERT_TRUE(command("AcquisitionStart"));
    fake.capture();
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->capture_timestamp, steady_clock::time_point{});
    EXPECT_EQ(frame->capture_event, CaptureEvent::unknown);
    EXPECT_NE(frame->host_timestamp, steady_clock::time_point{});
}

TEST_F(UvcNodeStream, BuffersBeyondTheDriverIndicesWaitForAFreeOne)
{
    fake.userptr_granted = 2;
    open(CaptureMode::zero_copy);
    for (int i = 0; i < 3; ++i)
    {
        stream->queue(buffer());
    }
    ASSERT_TRUE(command("AcquisitionStart"));
    for (std::size_t number = 0; number < 6; ++number)
    {
        fake.capture();
        auto frame = stream->wait(0ns);
        ASSERT_TRUE(frame) << frame.error().message();
        EXPECT_EQ(frame->status, FrameStatus::complete);
        EXPECT_EQ(frame->buffer.data(), buffers[number % 3].data());
        EXPECT_EQ(frame->buffer[0], number);
        stream->queue(frame->buffer);
    }
}

TEST_F(UvcNodeStream, ADriverThatDoesNotStopKeepsTheBuffers)
{
    open(CaptureMode::zero_copy);
    stream->queue(buffer());
    ASSERT_TRUE(command("AcquisitionStart"));
    fake.streamoff_error = EIO;
    EXPECT_EQ(error_of(command("AcquisitionStop")), Errc::device_error);
    EXPECT_TRUE(fake.streaming);
    fake.capture();
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->buffer.data(), buffers[0].data());

    stream->queue(frame->buffer);
    fake.streamoff_error = EIO;
    EXPECT_EQ(error_of(stream->close()), std::errc::io_error);
    EXPECT_TRUE(fake.streaming);
    EXPECT_TRUE(stream->close());
    EXPECT_FALSE(fake.streaming);
}

TEST_F(UvcNodeStream, ACopyDropsFramesThatStartedBeforeAnyBuffer)
{
    open(CaptureMode::copy);
    ASSERT_TRUE(command("AcquisitionStart"));
    fake.capture();
    std::this_thread::sleep_for(1ms);
    stream->queue(buffer());
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    fake.capture();
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->buffer[0], 1);
}

TEST_F(UvcNodeStream, ACopyCountsFramesInItsStatus)
{
    open(CaptureMode::copy);
    ASSERT_TRUE(command("AcquisitionStart"));
    fake.capture();
    std::this_thread::sleep_for(1ms);
    stream->queue(buffer());
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    fake.capture();
    auto complete = stream->wait(0ns);
    ASSERT_TRUE(complete);
    stream->queue(complete->buffer);
    fake.overrun = 100;
    fake.capture();
    ASSERT_TRUE(stream->wait(0ns));

    StreamStatus const status = stream->status();
    EXPECT_EQ(status.frames_complete, 1u);
    EXPECT_EQ(status.frames_incomplete, 1u);
    EXPECT_EQ(status.frames_dropped, 1u);
    EXPECT_EQ(status.packet_size, 0u);
    EXPECT_EQ(status.receive_buffer, 0);
}

TEST_F(UvcNodeStream, ACopyReportsADriverBufferItCannotGiveBack)
{
    open(CaptureMode::copy);
    stream->queue(buffer());
    ASSERT_TRUE(command("AcquisitionStart"));
    fake.capture();
    fake.qbuf_error = ENODEV;
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::min());
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::device_lost);
}

TEST_F(UvcNodeStream, ReadinessPollsTheNodeOnlyWhileADequeueCanProgress)
{
    open(CaptureMode::zero_copy);
    stream->queue(buffer());
    EXPECT_EQ(polled(*stream), -1);
    ASSERT_TRUE(command("AcquisitionStart"));
    EXPECT_EQ(polled(*stream), fake.fd);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::max());

    fake.capture();
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame);
    EXPECT_EQ(polled(*stream), -1);
    stream->queue(frame->buffer);
    EXPECT_EQ(polled(*stream), fake.fd);

    ASSERT_TRUE(command("AcquisitionStop"));
    EXPECT_EQ(polled(*stream), -1);
}

TEST_F(UvcNodeStream, AWaitWithNothingToDequeueReturnsAtOnce)
{
    open(CaptureMode::zero_copy);
    auto const stopped = steady_clock::now();
    EXPECT_EQ(error_of(stream->wait(1s)), Errc::timeout);
    EXPECT_LT(steady_clock::now() - stopped, 100ms);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::max());

    ASSERT_TRUE(command("AcquisitionStart"));
    EXPECT_EQ(polled(*stream), -1);
    auto const bufferless = steady_clock::now();
    EXPECT_EQ(error_of(stream->wait(1s)), Errc::timeout);
    EXPECT_LT(steady_clock::now() - bufferless, 100ms);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::max());
}

TEST_F(UvcNodeStream, ACopyPollsTheNodeWithoutBuffers)
{
    open(CaptureMode::copy);
    ASSERT_TRUE(command("AcquisitionStart"));
    EXPECT_EQ(polled(*stream), fake.fd);
}

TEST_F(UvcNodeStream, ARejectedBufferIsDueAtOnce)
{
    open(CaptureMode::zero_copy);
    stream->queue(buffer().first(SIZE - 1));
    ASSERT_TRUE(command("AcquisitionStart"));
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::min());
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::too_large);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::max());
}

TEST_F(UvcNodeStream, DestroyingAClosedStreamLeavesItsReplacementAttached)
{
    open(CaptureMode::zero_copy);
    ASSERT_TRUE(stream->close());
    auto replacement = v4l2::open_stream(*node, CaptureMode::zero_copy);
    ASSERT_TRUE(replacement);
    stream = std::move(*replacement);
    stream->queue(buffer());
    EXPECT_TRUE(command("AcquisitionStart"));
}

TEST_F(UvcNodeStream, CloseReleasesTheBuffersOfAFailedStart)
{
    open(CaptureMode::zero_copy);
    stream->queue(buffer());
    fake.streamon_error = EIO;
    fake.release_error = EIO;
    EXPECT_EQ(error_of(command("AcquisitionStart")), Errc::device_error);
    EXPECT_NE(fake.allocated(), 0u);

    fake.release_error = EIO;
    EXPECT_EQ(error_of(stream->close()), std::errc::io_error);
    EXPECT_NE(fake.allocated(), 0u);
    EXPECT_TRUE(stream->close());
    EXPECT_EQ(fake.allocated(), 0u);
}

TEST_F(UvcNodeStream, ADriverReportingMoreBytesThanTheBufferIsCut)
{
    open(CaptureMode::zero_copy);
    stream->queue(buffer());
    ASSERT_TRUE(command("AcquisitionStart"));
    fake.overrun = 100;
    fake.capture();
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->size, SIZE);
    EXPECT_EQ(frame->status, FrameStatus::too_large);
}

TEST_F(UvcNodeStream, ACopyReadsNoFurtherThanTheDriverBuffer)
{
    open(CaptureMode::copy);
    buffers.emplace_back(2 * SIZE, 0xEE);
    stream->queue(buffers.back());
    ASSERT_TRUE(command("AcquisitionStart"));
    fake.overrun = 100;
    fake.capture();
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->size, SIZE);
    EXPECT_EQ(frame->status, FrameStatus::too_large);
    EXPECT_EQ(buffers.back()[SIZE], 0xEE);
}

TEST_F(UvcNodeStream, ReportsTheCaptureMode)
{
    open(CaptureMode::zero_copy);
    EXPECT_EQ(stream->status().capture_mode, CaptureMode::zero_copy);
}

TEST_F(UvcNodeStream, ADriverTakingUserPointersCapturesIntoTheCallerBuffers)
{
    fake.userptr_alignment = 64;
    open(CaptureMode::zero_copy);
    stream->queue(buffer());
    ASSERT_TRUE(command("AcquisitionStart"));
    for (int i = 0; i < 3; ++i)
    {
        fake.capture();
        auto frame = stream->wait(0ns);
        ASSERT_TRUE(frame) << frame.error().message();
        EXPECT_EQ(frame->status, FrameStatus::complete);
        EXPECT_EQ(frame->buffer.data(), buffers[0].data());
        EXPECT_EQ(frame->buffer[0], i);
        stream->queue(frame->buffer);
    }
    EXPECT_EQ(stream->status().capture_mode, CaptureMode::zero_copy);
    EXPECT_EQ(fake.allocated(), 32u);
}

TEST_F(UvcNodeStream, ADriverRefusingTheFirstUserPointerFallsBackToACopy)
{
    fake.userptr_alignment = 64;
    open(CaptureMode::zero_copy);
    stream->queue(unaligned());
    stream->queue(unaligned());
    ASSERT_TRUE(command("AcquisitionStart"));
    EXPECT_EQ(stream->status().capture_mode, CaptureMode::copy);
    EXPECT_EQ(fake.allocated(), fake.mmap_granted);
    for (std::size_t number = 0; number < 4; ++number)
    {
        fake.capture();
        auto frame = stream->wait(0ns);
        ASSERT_TRUE(frame) << frame.error().message();
        EXPECT_EQ(frame->status, FrameStatus::complete);
        EXPECT_EQ(frame->buffer.data(), buffers[number % 2].data() + 8);
        EXPECT_EQ(frame->buffer[SIZE - 1], number);
        stream->queue(frame->buffer);
    }
}

TEST_F(UvcNodeStream, AFirstUserPointerRefusedAfterTheStartRestartsInACopy)
{
    fake.userptr_alignment = 64;
    open(CaptureMode::zero_copy);
    ASSERT_TRUE(command("AcquisitionStart"));
    stream->queue(unaligned());
    EXPECT_EQ(stream->status().capture_mode, CaptureMode::copy);
    EXPECT_TRUE(fake.streaming);
    EXPECT_EQ(polled(*stream), fake.fd);
    fake.capture();
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->buffer.data(), buffers[0].data() + 8);
}

TEST_F(UvcNodeStream, AnAcquisitionCapturesWithoutACopyWhereUserPointersNeedAlignment)
{
    fake.userptr_alignment = 64;
    auto opened = Acquisition::open(AnyCamera::open(std::make_unique<v4l2::Node>(fake.fd, Model{}, std::vector<uint32_t>{})), {},
                                    {.buffers = 2});
    ASSERT_TRUE(opened) << opened.error().message();
    result<void> stepped = make_unexpected(Errc::again);
    for (int i = 0; i < 100 and opened->state() != Acquisition::State::streaming; ++i)
    {
        stepped = opened->step();
        ASSERT_TRUE(stepped or stepped.error() == Errc::again) << stepped.error().message();
    }
    ASSERT_EQ(opened->state(), Acquisition::State::streaming);
    kickcam::Stream* acquired = opened->stream();
    EXPECT_EQ(acquired->status().capture_mode, CaptureMode::zero_copy);
    fake.capture();
    auto frame = acquired->wait(0ns);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(frame->buffer.data()) % PAGE_ALIGNMENT, 0u);
}

TEST_F(UvcNodeStream, AUserPointerRefusedAfterOneWasTakenFailsOneWaitAndComesBackWhileCaptureGoesOn)
{
    fake.userptr_alignment = 64;
    open(CaptureMode::zero_copy);
    stream->queue(buffer());
    stream->queue(buffer());
    ASSERT_TRUE(command("AcquisitionStart"));
    fake.capture();
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame);

    std::span<uint8_t> const refused = unaligned();
    stream->queue(refused);
    stream->queue(frame->buffer);
    EXPECT_EQ(stream->status().capture_mode, CaptureMode::zero_copy);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::min());
    EXPECT_EQ(error_of(stream->wait(0ns)), std::errc::invalid_argument);
    auto returned = stream->wait(0ns);
    ASSERT_TRUE(returned) << returned.error().message();
    EXPECT_EQ(returned->status, FrameStatus::aborted);
    EXPECT_EQ(returned->buffer.data(), refused.data());
    for (std::size_t number : {1, 0})
    {
        fake.capture();
        frame = stream->wait(0ns);
        ASSERT_TRUE(frame) << frame.error().message();
        EXPECT_EQ(frame->status, FrameStatus::complete);
        EXPECT_EQ(frame->buffer.data(), buffers[number].data());
        stream->queue(frame->buffer);
    }
}

TEST_F(UvcNodeStream, AUserPointerRefusedAfterOneWasTakenDoesNotFailTheRestart)
{
    fake.userptr_alignment = 64;
    open(CaptureMode::zero_copy);
    stream->queue(buffer());
    ASSERT_TRUE(command("AcquisitionStart"));
    ASSERT_TRUE(command("AcquisitionStop"));
    std::span<uint8_t> const refused = unaligned();
    stream->queue(refused);
    ASSERT_TRUE(command("AcquisitionStart"));
    EXPECT_EQ(stream->status().capture_mode, CaptureMode::zero_copy);
    EXPECT_EQ(error_of(stream->wait(0ns)), std::errc::invalid_argument);
    auto returned = stream->wait(0ns);
    ASSERT_TRUE(returned) << returned.error().message();
    EXPECT_EQ(returned->buffer.data(), refused.data());
    EXPECT_EQ(returned->status, FrameStatus::aborted);
    fake.capture();
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->buffer.data(), buffers[0].data());
}

TEST_F(UvcNodeStream, FallsBackToACopyWithoutUserPointers)
{
    fake.userptr = false;
    open(CaptureMode::zero_copy);
    kickcam::Stream const& generic = *stream;
    EXPECT_EQ(generic.status().capture_mode, CaptureMode::copy);
}

TEST_F(UvcNodeStream, ATegraSensorWriteReachesTheDriverAfterTheFirstFrame)
{
    ASSERT_NO_FATAL_FAILURE(open_tegra());
    auto gain = features->get<genapi::Float>("Gain");
    auto exposure = features->get<genapi::Float>("ExposureTime");
    ASSERT_TRUE(gain->set(20.0));
    EXPECT_FALSE(fake.controls.contains(TEGRA_GAIN));
    EXPECT_EQ(gain->get(), 20.0);

    stream->queue(buffer());
    stream->queue(buffer());
    ASSERT_TRUE(command("AcquisitionStart"));
    ASSERT_TRUE(exposure->set(4000.0));
    EXPECT_FALSE(fake.controls.contains(TEGRA_GAIN));
    EXPECT_FALSE(fake.controls.contains(TEGRA_EXPOSURE));

    fake.capture();
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(fake.controls[TEGRA_GAIN], 20);
    EXPECT_EQ(fake.controls[TEGRA_EXPOSURE], 4000);
    ASSERT_TRUE(gain->set(30.0));
    EXPECT_EQ(fake.controls[TEGRA_GAIN], 30);

    stream->queue(frame->buffer);
    ASSERT_TRUE(command("AcquisitionStop"));
    ASSERT_TRUE(gain->set(40.0));
    ASSERT_TRUE(command("AcquisitionStart"));
    EXPECT_EQ(fake.controls[TEGRA_GAIN], 30);
    fake.capture();
    ASSERT_TRUE(stream->wait(0ns));
    EXPECT_EQ(fake.controls[TEGRA_GAIN], 40);
}

TEST_F(UvcNodeStream, AHeldTegraWriteTheDriverRefusesFailsTheNextWait)
{
    ASSERT_NO_FATAL_FAILURE(open_tegra());
    ASSERT_TRUE(features->get<genapi::Float>("Gain")->set(20.0));
    stream->queue(buffer());
    ASSERT_TRUE(command("AcquisitionStart"));
    fake.control_error = EIO;
    fake.capture();
    EXPECT_TRUE(stream->wait(0ns));
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::device_error);
}

TEST_F(UvcNodeStream, ANodeAnotherApplicationStreamsIsAccessDenied)
{
    ASSERT_NO_FATAL_FAILURE(open_sizes(CaptureMode::zero_copy));
    auto* size = features->get<genapi::Enumeration>("FrameSize");
    fake.other_owner = true;
    EXPECT_EQ(error_of(size->set("Size32x8")), Errc::access_denied);
    stream->queue(buffer());
    EXPECT_EQ(error_of(command("AcquisitionStart")), Errc::access_denied);

    ASSERT_TRUE(stream->close());
    EXPECT_EQ(error_of(v4l2::open_stream(*node, CaptureMode::zero_copy)), Errc::access_denied);
    fake.other_owner = false;
    EXPECT_TRUE(size->set("Size32x8"));
}

TEST_F(UvcNodeStream, EbusyOverOurOwnBuffersIsBusy)
{
    ASSERT_NO_FATAL_FAILURE(open_sizes(CaptureMode::copy));
    auto* size = features->get<genapi::Enumeration>("FrameSize");
    stream->queue(buffer());
    fake.streamon_error = EIO;
    fake.release_error = EIO;
    EXPECT_EQ(error_of(command("AcquisitionStart")), Errc::device_error);
    ASSERT_NE(fake.allocated(), 0u);

    EXPECT_EQ(error_of(size->set("Size32x8")), Errc::busy);
    EXPECT_EQ(error_of(command("AcquisitionStart")), Errc::busy);
    ASSERT_TRUE(stream->close());
    EXPECT_TRUE(size->set("Size32x8"));

    auto reopened = v4l2::open_stream(*node, CaptureMode::copy);
    ASSERT_TRUE(reopened);
    stream = std::move(*reopened);
    ASSERT_TRUE(command("AcquisitionStart"));
    EXPECT_EQ(error_of(size->set(std::format("Size{}x{}", v4l2::FAKE_WIDTH, v4l2::FAKE_HEIGHT))), Errc::locked);
}
