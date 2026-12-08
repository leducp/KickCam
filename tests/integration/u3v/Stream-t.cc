#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <memory>
#include <vector>

#include "common/FakeU3v.h"
#include "common/allocations.h"
#include "common/helpers.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/Readiness.h"
#include "kickcam/genapi/NodeMap.h"
#include "u3v/Descriptors.h"
#include "u3v/UsbDevice.h"
#include "finish.h"

using namespace kickcam;
using namespace kickcam::genapi;
using namespace kickcam::u3v;

static_assert(Waitable<u3v::Stream>);

namespace
{
    using Halt = FakeU3v::Halt;

    constexpr uint64_t SIRM = FakeU3v::SIRM;
    constexpr std::size_t KIB = 1024;

    std::unique_ptr<u3v::Device> open_on(std::unique_ptr<FakeU3v> fake)
    {
        Function const function = *parse_descriptors(fake->descriptors, 1);
        auto opened = open_device(std::move(fake), function);
        if (not opened)
        {
            return nullptr;
        }
        return std::move(*opened);
    }

    class U3vStream : public testing::Test
    {
    protected:
        void SetUp() override
        {
            auto owned = std::make_unique<FakeU3v>();
            fake = owned.get();
            device = open_on(std::move(owned));
            ASSERT_NE(device, nullptr);
            auto xml = tools::until_done([&] { return device->xml(); });
            ASSERT_TRUE(xml);
            auto parsed = NodeMap::parse(*xml, *device);
            ASSERT_TRUE(parsed) << parsed.error().message();
            map = std::make_unique<NodeMap>(std::move(*parsed));
            ASSERT_TRUE(map->get<Integer>("TLParamsLocked")->set(1));
            open({0, 64 * KIB});
        }

        void TearDown() override
        {
            stream.reset();
        }

        void open(StreamOptions options)
        {
            stream.reset();
            auto opened = open_stream(*device, options, 0);
            ASSERT_TRUE(opened) << opened.error().message();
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

        result<Frame> wait_arriving(nanoseconds timeout)
        {
            std::array<bool, 1> ready{};
            auto const deadline = steady_clock::now() + timeout;
            while (steady_clock::now() < deadline)
            {
                fake->arrive(64);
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

        static bool holds(Frame const& frame, uint64_t block)
        {
            for (std::size_t i = 0; i < frame.size; ++i)
            {
                if (frame.buffer[i] != FakeU3v::pixel(block, i))
                {
                    ADD_FAILURE() << "byte " << i << " of block " << block;
                    return false;
                }
            }
            return frame.device_timestamp == nanoseconds{(block + 1) * 1000};
        }

        std::size_t halts_set(uint8_t endpoint) const
        {
            return static_cast<std::size_t>(std::ranges::count(fake->halts, Halt{endpoint, true}));
        }

        FakeU3v* fake{nullptr};
        std::unique_ptr<u3v::Device> device;
        std::unique_ptr<NodeMap> map;
        std::unique_ptr<kickcam::Stream> stream;
        std::vector<std::vector<uint8_t>> buffers;
    };
}

TEST_F(U3vStream, OpenProgramsTheTransfersAndEnables)
{
    EXPECT_EQ(fake->value(SIRM + 0x18, 4), 1024u);
    EXPECT_EQ(fake->value(SIRM + 0x1C, 4), 64 * KIB);
    EXPECT_EQ(fake->value(SIRM + 0x20, 4), 4u);
    EXPECT_EQ(fake->value(SIRM + 0x24, 4), 640 * 480 - 4 * 64 * KIB);
    EXPECT_EQ(fake->value(SIRM + 0x28, 4), 0u);
    EXPECT_EQ(fake->value(SIRM + 0x2C, 4), 1024u);
    EXPECT_EQ(fake->value(SIRM + 0x04, 4), 1u);
    EXPECT_EQ(fake->enables, 1);
    EXPECT_EQ(fake->halts.back(), (Halt{FakeU3v::STREAM, false}));
    EXPECT_EQ(fake->id_errors, 0);
}

TEST_F(U3vStream, FramesLandInTheBuffers)
{
    queue(3);
    ASSERT_TRUE(start());
    for (uint64_t number = 0; number < 3; ++number)
    {
        auto frame = stream->wait(1s);
        ASSERT_TRUE(frame) << frame.error().message();
        EXPECT_EQ(frame->status, FrameStatus::complete);
        EXPECT_EQ(frame->size, 640u * 480);
        EXPECT_EQ(frame->block_id, number);
        EXPECT_EQ(frame->pixel_format, pfnc::Mono8);
        EXPECT_EQ(frame->width, 640u);
        EXPECT_EQ(frame->height, 480u);
        EXPECT_TRUE(holds(*frame, number));
        EXPECT_EQ(frame->buffer.data(), buffers[number].data());
    }
    EXPECT_EQ(fake->urb_errors, 0);
}

TEST_F(U3vStream, TheLastBytesGoThroughScratchUnlessTheBufferHasRoom)
{
    ASSERT_TRUE(map->get<Integer>("TLParamsLocked")->set(0));
    ASSERT_TRUE(map->get<Integer>("Width")->set(641));
    ASSERT_TRUE(map->get<Integer>("TLParamsLocked")->set(1));
    open({0, 64 * KIB});
    ASSERT_EQ(payload() % 1024, 480u);
    EXPECT_EQ(fake->value(SIRM + 0x28, 4), 1024u);

    stream->queue(buffer(payload()));
    stream->queue(buffer(payload() + 1024));
    ASSERT_TRUE(start());
    for (uint64_t number = 0; number < 2; ++number)
    {
        auto frame = stream->wait(1s);
        ASSERT_TRUE(frame);
        EXPECT_EQ(frame->status, FrameStatus::complete);
        EXPECT_EQ(frame->size, payload());
        EXPECT_EQ(frame->width, 641u);
        EXPECT_TRUE(holds(*frame, number));
    }
    EXPECT_EQ(buffers[1][payload()], 0xEE);
    EXPECT_EQ(fake->urb_errors, 0);
}

TEST_F(U3vStream, ReadinessFollowsTheTransfers)
{
    EXPECT_EQ(polled(*stream), -1);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::max());
    queue(2);
    EXPECT_LE(readiness(*stream).due, steady_clock::now());
    ASSERT_TRUE(start());
    for (uint64_t number = 0; number < 2; ++number)
    {
        auto frame = wait_arriving(1s);
        ASSERT_TRUE(frame) << frame.error().message();
        EXPECT_EQ(frame->status, FrameStatus::complete);
        EXPECT_TRUE(holds(*frame, number));
    }
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    EXPECT_EQ(polled(*stream), -1);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::max());

    stream->queue(buffers[0]);
    ASSERT_TRUE(stream->wait(0ns).error() == Errc::timeout);
    EXPECT_EQ(polled(*stream), fake->descriptor().fd);
    auto frame = wait_arriving(1s);
    ASSERT_TRUE(frame);
    EXPECT_TRUE(holds(*frame, 2));
}

TEST_F(U3vStream, AZeroTimeoutTakesOnlyWhatArrived)
{
    queue(2);
    ASSERT_TRUE(start());
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    // A block: the leader, 4 x 64 transfers of 1024 bytes, 44 for the last payload transfer, the trailer.
    std::size_t const packets = 1 + 4 * 64 + 44 + 1;
    fake->arrive(packets / 2);
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    fake->arrive(packets);
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->block_id, 0u);
    EXPECT_TRUE(holds(*frame, 0));
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
}

TEST_F(U3vStream, AShortPayloadMissesPackets)
{
    fake->short_payload = {1};
    queue(3);
    ASSERT_TRUE(start());
    EXPECT_EQ(stream->wait(1s)->status, FrameStatus::complete);
    auto cut = stream->wait(1s);
    ASSERT_TRUE(cut);
    EXPECT_EQ(cut->status, FrameStatus::missing_packets);
    EXPECT_EQ(cut->size, payload() / 2);
    EXPECT_TRUE(holds(*cut, 1));
    EXPECT_EQ(cut->buffer[payload() / 2], 0xEE);
    auto next = stream->wait(1s);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->status, FrameStatus::complete);
    EXPECT_EQ(next->block_id, 2u);
    EXPECT_EQ(fake->enables, 1);
}

TEST_F(U3vStream, AnOverrunIsTooLarge)
{
    fake->overrun = {0};
    queue(1);
    ASSERT_TRUE(start());
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::too_large);
    EXPECT_EQ(frame->size, payload());
}

TEST_F(U3vStream, NothingAfterAShortTransferIsValid)
{
    fake->padded = {0};
    queue(2);
    ASSERT_TRUE(start());
    auto padded = stream->wait(1s);
    ASSERT_TRUE(padded);
    EXPECT_EQ(padded->status, FrameStatus::aborted);
    EXPECT_EQ(padded->size, 0u);
    EXPECT_EQ(stream->wait(1s)->status, FrameStatus::complete);
    EXPECT_EQ(fake->enables, 1);
}

TEST_F(U3vStream, DroppedBlocksLeaveAGap)
{
    fake->dropped = {1};
    queue(2);
    ASSERT_TRUE(start());
    EXPECT_EQ(stream->wait(1s)->block_id, 0u);
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->block_id, 2u);
    EXPECT_TRUE(holds(*frame, 2));
}

TEST_F(U3vStream, TheStatusCountsTheFramesReturned)
{
    fake->short_payload = {1};
    fake->dropped = {2};
    queue(3);
    ASSERT_TRUE(start());
    for (int i = 0; i < 3; ++i)
    {
        ASSERT_TRUE(stream->wait(1s));
    }
    StreamStatus const status = stream->status();
    EXPECT_EQ(status.frames_complete, 2u);
    EXPECT_EQ(status.frames_incomplete, 1u);
    EXPECT_EQ(status.frames_dropped, 0u); // the device drops: block_id skips
    EXPECT_EQ(status.capture_mode, CaptureMode::zero_copy);
}

TEST_F(U3vStream, AChunkBlockAbortsInStep)
{
    fake->chunk_only = {1};
    queue(3);
    ASSERT_TRUE(start());
    EXPECT_EQ(stream->wait(1s)->status, FrameStatus::complete);
    auto chunk = stream->wait(1s);
    ASSERT_TRUE(chunk);
    EXPECT_EQ(chunk->status, FrameStatus::aborted);
    EXPECT_EQ(chunk->block_id, 1u);
    EXPECT_EQ(chunk->buffer.data(), buffers[1].data());
    auto next = stream->wait(1s);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->status, FrameStatus::complete);
    EXPECT_EQ(next->block_id, 2u);
    EXPECT_EQ(fake->enables, 1);
}

namespace
{
    enum class Fault
    {
        bad_leader,
        wrong_trailer,
        stall,
    };

    class U3vRecovery : public U3vStream, public testing::WithParamInterface<Fault>
    {
    };
}

TEST_P(U3vRecovery, TheBlocksInFlightAbortAndTheStreamStartsAgain)
{
    switch (GetParam())
    {
        case Fault::bad_leader:    { fake->bad_leader = {1}; break; }
        case Fault::wrong_trailer: { fake->wrong_trailer = {1}; break; }
        case Fault::stall:         { fake->stalled = {1}; break; }
    }
    queue(5);
    ASSERT_TRUE(start());
    auto first = stream->wait(1s);
    ASSERT_TRUE(first);
    EXPECT_EQ(first->status, FrameStatus::complete);

    std::size_t aborted = 0;
    auto frame = stream->wait(1s);
    while (frame and frame->status == FrameStatus::aborted)
    {
        EXPECT_EQ(frame->buffer.data(), buffers[1 + aborted].data());
        ++aborted;
        frame = stream->wait(1s);
    }
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_GE(aborted, 1u);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->block_id, 0u);
    EXPECT_EQ(frame->buffer.data(), buffers[1 + aborted].data());
    EXPECT_TRUE(holds(*frame, 2));
    EXPECT_EQ(fake->enables, 2);
    EXPECT_EQ(fake->value(SIRM + 0x04, 4), 1u);
    std::size_t halted = 2;
    if (GetParam() == Fault::stall)
    {
        halted = 1;
    }
    EXPECT_EQ(halts_set(FakeU3v::STREAM), halted);
    EXPECT_EQ(fake->urb_errors, 0);
}

INSTANTIATE_TEST_SUITE_P(Faults, U3vRecovery, testing::Values(Fault::bad_leader, Fault::wrong_trailer, Fault::stall));

TEST_F(U3vStream, AFailedRecoveryFailsTheNextWait)
{
    fake->stalled = {1};
    queue(3);
    ASSERT_TRUE(start());
    ASSERT_TRUE(stream->wait(1s));
    fake->answer = [](FakeU3v::Command const& command, std::vector<std::vector<uint8_t>>& replies)
    {
        if (command.command == 0x0802 and command.address == SIRM + 0x04)
        {
            replies = {FakeU3v::ack(0xA004, 0x0803, command.id, {0, 0, 0, 0})};
        }
    };
    auto aborted = stream->wait(1s);
    ASSERT_TRUE(aborted);
    EXPECT_EQ(aborted->status, FrameStatus::aborted);
    while (true)
    {
        auto next = stream->wait(1s);
        if (not next)
        {
            EXPECT_EQ(next.error(), Errc::device_error);
            break;
        }
        EXPECT_EQ(next->status, FrameStatus::aborted);
    }

    stream->queue(buffers[0]);
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::device_error);
    EXPECT_EQ(fake->in_flight(), 0u);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::min());
    fake->answer = {};
    EXPECT_TRUE(stream->close());
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
}

TEST_F(U3vStream, ARecoveryWaitsForItsCancelledTransfersWithoutBlocking)
{
    fake->bad_leader = {0};
    queue(2);
    ASSERT_TRUE(start());
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    // Block 0 only: the leader, 4 x 64 transfers of 1024 bytes, 44 for the last payload transfer, the trailer.
    fake->arrive(1 + 4 * 64 + 44 + 1);
    ASSERT_TRUE(stop());
    fake->stuck = true;

    auto const before = steady_clock::now();
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    EXPECT_LT(steady_clock::now() - before, 500ms);
    EXPECT_GT(fake->in_flight(), 0u);
    EXPECT_EQ(polled(*stream), fake->descriptor().fd);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::max());
    EXPECT_EQ(fake->enables, 1);

    fake->stuck = false;
    ASSERT_TRUE(start());
    for (std::size_t i = 0; i < 2; ++i)
    {
        auto aborted = stream->wait(1s);
        ASSERT_TRUE(aborted) << aborted.error().message();
        EXPECT_EQ(aborted->status, FrameStatus::aborted);
        EXPECT_EQ(aborted->buffer.data(), buffers[i].data());
    }
    EXPECT_EQ(fake->enables, 2);
    stream->queue(buffers[0]);
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->block_id, 0u);
    EXPECT_TRUE(holds(*frame, 2));
}

TEST_F(U3vStream, AnUnplugFailsWithDeviceLost)
{
    queue(3);
    ASSERT_TRUE(start());
    ASSERT_TRUE(stream->wait(1s));
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    fake->arrive(10);
    fake->unplug();
    EXPECT_EQ(error_of(stream->wait(1s)), Errc::device_lost);
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::device_lost);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::min());
    fake->answer = {};
    EXPECT_TRUE(stream->close());
    EXPECT_EQ(fake->in_flight(), 0u);
}

TEST_F(U3vStream, StopAndStartKeepTheStream)
{
    queue(4);
    ASSERT_TRUE(start());
    ASSERT_TRUE(stream->wait(1s));
    ASSERT_TRUE(stop());
    EXPECT_EQ(error_of(stream->wait(20ms)), Errc::timeout);
    ASSERT_TRUE(start());
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->block_id, 1u);
    EXPECT_EQ(frame->buffer.data(), buffers[1].data());
    EXPECT_TRUE(holds(*frame, 1));
}

TEST_F(U3vStream, CloseGivesTheBuffersBackAndFlushesTheDevice)
{
    queue(3);
    ASSERT_TRUE(start());
    ASSERT_TRUE(stream->wait(1s));
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    fake->arrive(100);
    ASSERT_TRUE(stream->close());
    EXPECT_EQ(fake->in_flight(), 0u);
    EXPECT_EQ(fake->value(SIRM + 0x04, 4), 0u);
    EXPECT_EQ(fake->halts.back(), (Halt{FakeU3v::STREAM, false}));
    EXPECT_EQ(halts_set(FakeU3v::STREAM), 2u);
    EXPECT_TRUE(stream->close());
    EXPECT_EQ(error_of(stream->wait(10ms)), Errc::timeout);

    open({0, 64 * KIB});
    queue(1);
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->block_id, 0u);
    EXPECT_TRUE(holds(*frame, 2));
}

TEST_F(U3vStream, AFailedCancelKeepsTheBuffersUntilReaped)
{
    queue(2);
    ASSERT_TRUE(start());
    ASSERT_TRUE(stream->wait(1s));
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    ASSERT_GT(fake->in_flight(), 0u);
    fake->reap_error = make_error_code(Errc::device_error);
    EXPECT_EQ(error_of(stream->close()), Errc::device_error);
    fake->reap_error = {};
    EXPECT_TRUE(stream->close());
    EXPECT_EQ(error_of(stream->wait(10ms)), Errc::timeout);
}

TEST_F(U3vStream, AFailedDisableAfterTheCancelLeavesTheDeviceUsable)
{
    queue(2);
    ASSERT_TRUE(start());
    ASSERT_TRUE(stream->wait(1s));
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    fake->answer = [](FakeU3v::Command const& command, std::vector<std::vector<uint8_t>>& replies)
    {
        if (command.command == 0x0802 and command.address == SIRM + 0x04)
        {
            replies = {FakeU3v::ack(0xA004, 0x0803, command.id, {0, 0, 0, 0})};
        }
    };
    stream.reset();
    fake->answer = {};
    EXPECT_EQ(fake->in_flight(), 0u);
    open({0, 64 * KIB});
}

TEST_F(U3vStream, AClosedStreamLeavesItsReplacementAlone)
{
    ASSERT_TRUE(stream->close());
    auto replacement = open_stream(*device, {0, 64 * KIB}, 0);
    ASSERT_TRUE(replacement);
    (*replacement)->queue(buffer(payload()));
    ASSERT_TRUE(start());
    EXPECT_EQ(error_of((*replacement)->wait(0ns)), Errc::timeout);
    fake->arrive(1000);

    EXPECT_EQ(error_of(stream->wait(10ms)), Errc::timeout);
    stream.reset();
    EXPECT_TRUE(dynamic_cast<UsbDevice&>(*device).attached());
    auto frame = (*replacement)->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_TRUE(holds(*frame, 0));
}

TEST_F(U3vStream, TransfersLeftByADestroyedStreamKeepTheirMemory)
{
    queue(2);
    ASSERT_TRUE(start());
    ASSERT_TRUE(stream->wait(1s));
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    fake->arrive(10);
    fake->stuck = true;
    fake->reap_error = make_error_code(Errc::device_error);
    stream.reset();
    EXPECT_GT(fake->in_flight(), 0u);
    EXPECT_EQ(error_of(open_stream(*device, {0, 64 * KIB}, 0)), Errc::not_available);

    // Queued transfers can still write into the stream's trailer storage.
    fake->reap_error = {};
    fake->arrive(1000);
    EXPECT_EQ(fake->in_flight(), 0u);
    EXPECT_EQ(error_of(open_stream(*device, {0, 64 * KIB}, 0)), Errc::not_available);
}

TEST_F(U3vStream, SmallBuffersComeBackUnused)
{
    stream->queue(buffer(payload() - 1));
    stream->queue(buffer(payload()));
    ASSERT_TRUE(start());
    auto small = stream->wait(1s);
    ASSERT_TRUE(small);
    EXPECT_EQ(small->status, FrameStatus::too_large);
    EXPECT_EQ(small->size, 0u);
    EXPECT_EQ(small->buffer.data(), buffers[0].data());
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->buffer.data(), buffers[1].data());
    EXPECT_TRUE(holds(*frame, 0));
}

TEST_F(U3vStream, ALoneSmallBufferComesBackAtOnce)
{
    stream->queue(buffer(payload() - 1));
    ASSERT_TRUE(start());
    auto small = stream->wait(0ns);
    ASSERT_TRUE(small);
    EXPECT_EQ(small->status, FrameStatus::too_large);
    EXPECT_EQ(small->buffer.data(), buffers[0].data());
}

TEST_F(U3vStream, AStarvedDeviceWaitsForTheNextBuffer)
{
    queue(1);
    ASSERT_TRUE(start());
    auto first = stream->wait(1s);
    ASSERT_TRUE(first);
    EXPECT_EQ(error_of(stream->wait(20ms)), Errc::timeout);
    EXPECT_EQ(fake->in_flight(), 0u);
    stream->queue(first->buffer);
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->block_id, 1u);
    EXPECT_TRUE(holds(*frame, 1));
}

TEST_F(U3vStream, AllocatesNothingWhileStreaming)
{
    queue(2);
    ASSERT_TRUE(start());
    for (int i = 0; i < 2; ++i)
    {
        auto frame = stream->wait(1s);
        ASSERT_TRUE(frame);
        stream->queue(frame->buffer);
    }
    std::size_t const before = allocations();
    int complete = 0;
    for (int i = 0; i < 3; ++i)
    {
        auto frame = stream->wait(1s);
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

TEST_F(U3vStream, ASubmitWithoutKernelMemoryIsRetried)
{
    fake->enomem = 3;
    queue(1);
    ASSERT_TRUE(start());
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(fake->enomem, 0);
    EXPECT_EQ(fake->urb_errors, 0);
}

TEST_F(U3vStream, InFlightBytesStayUnderTheBudget)
{
    open({128 * KIB, 32 * KIB});
    queue(3);
    ASSERT_TRUE(start());
    for (uint64_t number = 0; number < 3; ++number)
    {
        auto frame = stream->wait(1s);
        ASSERT_TRUE(frame);
        EXPECT_TRUE(holds(*frame, number));
    }
    EXPECT_GT(fake->peak_bytes, 64 * KIB);
    EXPECT_LE(fake->peak_bytes, 128 * KIB);
}

TEST_F(U3vStream, OptionsOutsideTheirRangeFail)
{
    stream.reset();
    EXPECT_EQ(error_of(open_stream(*device, {4 << 20}, 4 << 20)), std::errc::not_enough_memory);
    EXPECT_EQ(error_of(open_stream(*device, {0, 512}, 0)), Errc::out_of_range);
    EXPECT_EQ(error_of(open_stream(*device, {512}, 0)), Errc::out_of_range);
    EXPECT_TRUE(open_stream(*device, {4 << 20}, 16 << 20));
}

TEST_F(U3vStream, TheStandardPayloadModeIsSelected)
{
    stream.reset();
    fake->store(SIRM + 0x00, (10u << 24) | 1, 4);
    fake->store(SIRM + 0x30, 0x3, 4);
    fake->store(SIRM + 0x34, 0x2, 4);
    open({0, 64 * KIB});
    EXPECT_EQ(fake->value(SIRM + 0x34, 4), 1u);
    queue(1);
    ASSERT_TRUE(start());
    EXPECT_EQ(stream->wait(1s)->status, FrameStatus::complete);

    stream.reset();
    fake->store(SIRM + 0x30, 0x2, 4);
    EXPECT_EQ(error_of(open_stream(*device, {}, 0)), Errc::not_implemented);
}

TEST_F(U3vStream, AControlOnlyDeviceHasNoStream)
{
    auto owned = std::make_unique<FakeU3v>();
    owned->store(FakeU3v::SBRM + 0x04, 0x2, 8);
    auto control_only = open_on(std::move(owned));
    ASSERT_NE(control_only, nullptr);
    EXPECT_EQ(error_of(open_stream(*control_only, {}, 0)), Errc::not_available);
}
