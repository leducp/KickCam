#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <type_traits>
#include <vector>

#include "common/allocations.h"
#include "common/helpers.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/Requests.h"
#include "kickcam/VirtualDevice.h"
#include "kickcam/camera.h"

using namespace kickcam;
using namespace kickcam::genapi;

static_assert(camera<VirtualCamera>);
static_assert(not std::is_copy_assignable_v<VirtualDevice>);
static_assert(not std::is_copy_constructible_v<VirtualStream> and not std::is_copy_assignable_v<VirtualStream>);

namespace
{
    class VirtualDeviceTest : public testing::Test
    {
    protected:
        void SetUp() override
        {
            auto created = std::make_unique<VirtualDevice>("Simulated Sensor");
            device = created.get();
            device->add({.name = "Width", .kind = FeatureKind::integer, .category = "ImageFormatControl", .stream_locked = true,
                         .min = "16", .max = "4096", .inc = "4",
                         .get = [this]() -> result<int64_t> { return width; },
                         .set = [this](int64_t value) -> result<void> { width = value; return {}; }});
            device->add({.name = "ExposureTime", .kind = FeatureKind::floating, .category = "AcquisitionControl", .min = "10",
                         .max = "100000", .unit = "us", .get_float = [this]() -> result<double> { return exposure; },
                         .set_float = [this](double value) -> result<void> { exposure = value; return {}; }});
            device->add({.name = "Gain", .kind = FeatureKind::floating, .category = "AnalogControl", .min = "0", .max = "48",
                         .get_float = []() -> result<double> { return make_unexpected(Errc::busy); },
                         .set_float = [](double) -> result<void> { return {}; }});
            auto opened = VirtualCamera::opening(std::move(created))->step();
            ASSERT_TRUE(opened) << opened.error().detail;
            camera = std::move(*opened);
        }

        void start()
        {
            auto opened = VirtualStream::open(*device);
            ASSERT_TRUE(opened);
            stream = std::move(*opened);
            for (auto& buffer : buffers)
            {
                stream->queue(buffer);
            }
            ASSERT_TRUE(camera->features().get<Command>("AcquisitionStart")->execute());
        }

        Frame header(uint64_t block_id) const
        {
            Frame frame{};
            frame.status = FrameStatus::complete;
            frame.block_id = block_id;
            frame.pixel_format = pfnc::Mono8;
            frame.width = 4;
            frame.height = 2;
            frame.device_timestamp = nanoseconds{block_id};
            frame.capture_timestamp = steady_clock::time_point{seconds{block_id}};
            frame.capture_event = CaptureEvent::start_of_exposure;
            return frame;
        }

        int64_t width{640};
        double exposure{1000.0};
        std::array<std::array<uint8_t, 8>, 2> buffers{};
        VirtualDevice* device{nullptr};
        std::unique_ptr<VirtualCamera> camera;
        std::unique_ptr<VirtualStream> stream;
    };
}

TEST_F(VirtualDeviceTest, FeaturesFromTheList)
{
    NodeMap& features = camera->features();
    EXPECT_TRUE(features.get<Integer>("Width")->set(800));
    EXPECT_EQ(width, 800);
    EXPECT_EQ(features.get<Integer>("Width")->max(), 4096);
    EXPECT_EQ(error_of(features.get<Integer>("Width")->set(802)), Errc::out_of_range);
    EXPECT_TRUE(features.get<Float>("ExposureTime")->set(250.0));
    EXPECT_EQ(exposure, 250.0);
    EXPECT_EQ(error_of(features.get<Float>("Gain")->get()), Errc::busy);

    std::vector<std::string> root;
    for (Node const* category : features.get<Category>("Root")->features())
    {
        root.push_back(category->name());
    }
    EXPECT_EQ(root, (std::vector<std::string>{"DeviceControl", "AcquisitionControl", "TransportLayerControl", "ImageFormatControl",
                                              "AnalogControl"}));
}

TEST_F(VirtualDeviceTest, AcquisitionNeedsAStreamAndLocksTheMode)
{
    Command& start_command = *camera->features().get<Command>("AcquisitionStart");
    EXPECT_EQ(error_of(start_command.execute()), Errc::not_available);
    EXPECT_FALSE(device->acquiring());

    start();
    EXPECT_TRUE(device->acquiring());
    EXPECT_EQ(camera->features().get<Integer>("TLParamsLocked")->get(), 1);
    EXPECT_EQ(error_of(camera->features().get<Integer>("Width")->set(800)), Errc::locked);
    EXPECT_TRUE(camera->features().get<Float>("ExposureTime")->set(500.0));

    ASSERT_TRUE(camera->features().get<Command>("AcquisitionStop")->execute());
    EXPECT_FALSE(device->acquiring());
    EXPECT_TRUE(camera->features().get<Integer>("Width")->set(800));
}

TEST_F(VirtualDeviceTest, PushedFramesLandInQueuedBuffers)
{
    std::array<uint8_t, 8> const payload{1, 2, 3, 4, 5, 6, 7, 8};
    EXPECT_FALSE(device->push(payload, header(1))); // no stream
    start();
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::max());

    std::size_t const before = allocations();
    EXPECT_TRUE(device->push(payload, header(1)));
    EXPECT_TRUE(device->push(std::span{payload}.first(3), header(2)));
    EXPECT_FALSE(device->push(payload, header(3))); // both buffers hold a frame
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::min());

    auto first = stream->wait(0ns);
    ASSERT_TRUE(first);
    EXPECT_EQ(first->buffer.data(), buffers[0].data());
    EXPECT_EQ(first->size, 8);
    EXPECT_EQ(first->block_id, 1);
    EXPECT_EQ(first->pixel_format, pfnc::Mono8);
    EXPECT_EQ(first->status, FrameStatus::complete);
    EXPECT_EQ(first->device_timestamp, 1ns);
    EXPECT_EQ(first->capture_timestamp, steady_clock::time_point{1s});
    EXPECT_EQ(first->capture_event, CaptureEvent::start_of_exposure);
    EXPECT_GE(first->host_timestamp, first->capture_timestamp);
    EXPECT_EQ(buffers[0], payload);
    auto second = stream->wait(0ns);
    ASSERT_TRUE(second);
    EXPECT_EQ(second->buffer.data(), buffers[1].data());
    EXPECT_EQ(second->size, 3);
    EXPECT_EQ(second->block_id, 2);
    EXPECT_EQ(allocations() - before, 0);
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);

    stream->queue(first->buffer);
    std::array<uint8_t, 12> const large{};
    EXPECT_TRUE(device->push(large, header(4)));
    auto truncated = stream->wait(0ns);
    ASSERT_TRUE(truncated);
    EXPECT_EQ(truncated->size, 8);
    EXPECT_EQ(truncated->status, FrameStatus::too_large);

    StreamStatus const status = stream->status();
    EXPECT_EQ(status.capture_mode, CaptureMode::copy);
    EXPECT_EQ(status.frames_complete, 2u);
    EXPECT_EQ(status.frames_incomplete, 1u);
    EXPECT_EQ(status.frames_dropped, 1u);
}

TEST_F(VirtualDeviceTest, BuffersSurviveStopAndCloseReleasesThem)
{
    std::array<uint8_t, 4> const payload{9, 9, 9, 9};
    start();
    ASSERT_TRUE(camera->features().get<Command>("AcquisitionStop")->execute());
    EXPECT_FALSE(device->push(payload, header(1)));
    EXPECT_EQ(stream->status().frames_dropped, 0u);
    ASSERT_TRUE(camera->features().get<Command>("AcquisitionStart")->execute());
    EXPECT_TRUE(device->push(payload, header(1)));
    EXPECT_TRUE(device->push(payload, header(2)));

    EXPECT_TRUE(stream->close());
    EXPECT_FALSE(device->acquiring());
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    stream.reset();
    start();
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    EXPECT_TRUE(device->push(payload, header(3)));
    EXPECT_EQ(stream->wait(0ns)->block_id, 3);
}

TEST_F(VirtualDeviceTest, BusyUntilATime)
{
    steady_clock::time_point const until = steady_clock::now() + 1h;
    device->busy_until(until);
    EXPECT_EQ(device->ready_at(), until);
    EXPECT_EQ(error_of(camera->features().get<Float>("ExposureTime")->set(50.0)), Errc::busy);
    EXPECT_EQ(error_of(device->xml()), Errc::busy);
    EXPECT_EQ(error_of(VirtualStream::open(*device)), Errc::busy);

    Request request{camera->requests(), *camera->features().get<Float>("ExposureTime")};
    steady_clock::time_point const now = steady_clock::now();
    request.set(50.0, now + 2h);
    camera->requests().step(now);
    EXPECT_EQ(request.status(), RequestStatus::queued);
    EXPECT_EQ(readiness(camera->requests()).due, until);

    device->busy_until(steady_clock::time_point::min());
    camera->requests().step(until);
    EXPECT_EQ(request.status(), RequestStatus::done);
    EXPECT_EQ(exposure, 50.0);
}

TEST_F(VirtualDeviceTest, TimeoutAndBusyCarryNoDetailAndAllocateNothing)
{
    start();
    device->busy_until(steady_clock::now() + 1h);
    std::array<uint8_t, 4> word{};

    std::size_t const before = allocations();
    auto timeout = stream->wait(0ns);
    auto busy = device->read(0, word);
    std::size_t const during = allocations() - before;

    EXPECT_EQ(during, 0u);
    ASSERT_FALSE(timeout);
    EXPECT_EQ(timeout.error(), Errc::timeout);
    EXPECT_TRUE(timeout.error().detail.empty());
    ASSERT_FALSE(busy);
    EXPECT_EQ(busy.error(), Errc::busy);
    EXPECT_TRUE(busy.error().detail.empty());
}

TEST_F(VirtualDeviceTest, LostDevice)
{
    std::array<uint8_t, 4> const payload{};
    start();
    EXPECT_TRUE(device->push(payload, header(1)));
    device->lose();
    EXPECT_FALSE(device->acquiring());
    EXPECT_FALSE(device->push(payload, header(2)));
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::min());
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::device_lost);
    EXPECT_EQ(error_of(camera->features().get<Integer>("Width")->get()), Errc::device_lost);
    EXPECT_EQ(error_of(device->xml()), Errc::device_lost);
    stream.reset();
    EXPECT_EQ(error_of(VirtualStream::open(*device)), Errc::device_lost);
}
