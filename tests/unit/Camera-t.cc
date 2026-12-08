#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <string_view>
#include <thread>

#include "common/CameraHelpers.h"
#include "common/helpers.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/Readiness.h"
#include "kickcam/Requests.h"
#include "kickcam/VirtualDevice.h"
#include "kickcam/camera.h"
#include "finish.h"

using namespace kickcam;

static_assert(Waitable<AnyCamera>);
static_assert(Waitable<Opening<AnyCamera>>);

namespace
{
    Error open_error(std::string_view spec)
    {
        auto opened = AnyCamera::open(spec);
        EXPECT_FALSE(opened) << spec;
        if (opened)
        {
            return {};
        }
        return opened.error();
    }


}

TEST(AnyCameraSpec, RejectsAMalformedSpec)
{
    for (std::string_view spec : {"", "gev", "gev:", "/dev/video0", ":/dev/video0", "ftp:camera"})
    {
        EXPECT_EQ(open_error(spec).code, Errc::invalid_parameter) << spec;
    }
    Error const address = open_error("gev:camera.local");
    EXPECT_EQ(address.code, Errc::invalid_parameter);
    EXPECT_EQ(address.detail, "gev:camera.local: camera.local is not an IPv4 address");
    EXPECT_NE(open_error("ftp:camera").detail.find("unknown transport ftp"), std::string::npos);
}


namespace
{
    constexpr int64_t WIDTH = 8;
    constexpr int64_t HEIGHT = 4;

    struct Sensor
    {
        Sensor()
        {
            device.add({.name = "Width", .kind = FeatureKind::integer, .category = "ImageFormatControl", .stream_locked = true,
                        .min = "4", .max = "64", .get = [this]() -> result<int64_t> { return width; },
                        .set = [this](int64_t value) -> result<void> { width = value; return {}; }});
            device.add({.name = "Height", .kind = FeatureKind::integer, .category = "ImageFormatControl", .access = genapi::Access::RO,
                        .get = []() -> result<int64_t> { return HEIGHT; }});
            device.add({.name = "PayloadSize", .kind = FeatureKind::integer, .category = "TransportLayerControl",
                        .access = genapi::Access::RO, .get = [this]() -> result<int64_t> { return width * HEIGHT; }});
        }

        Sensor(Sensor const&) = delete;
        Sensor& operator=(Sensor const&) = delete;

        bool push(uint64_t block_id)
        {
            std::vector<uint8_t> const payload(static_cast<std::size_t>(width * HEIGHT), static_cast<uint8_t>(block_id));
            Frame header{};
            header.status = FrameStatus::complete;
            header.block_id = block_id;
            header.pixel_format = pfnc::Mono8;
            header.width = static_cast<uint32_t>(width);
            header.height = HEIGHT;
            return device.push(payload, header);
        }

        int64_t width{WIDTH};
        VirtualDevice device{"Simulated sensor"};
    };

    std::unique_ptr<AnyCamera> open(VirtualDevice& device)
    {
        auto opening = AnyCamera::open(device);
        EXPECT_TRUE(opening);
        if (not opening)
        {
            return nullptr;
        }
        auto camera = tools::finish(**opening);
        EXPECT_TRUE(camera) << camera.error().code.message() << ' ' << camera.error().detail;
        if (not camera)
        {
            return nullptr;
        }
        return std::move(*camera);
    }

    class AnyCameraVirtual : public testing::Test
    {
    protected:
        void SetUp() override
        {
            camera = open(sensor.device);
            ASSERT_NE(camera, nullptr);
        }

        Sensor sensor;
        std::unique_ptr<AnyCamera> camera; // after sensor: destroyed first
        Buffers buffers{2, WIDTH * HEIGHT};
    };
}

TEST(AnyCameraVirtualOpening, WaitsWhileTheDeviceIsBusy)
{
    Sensor sensor;
    auto const until = steady_clock::now() + 20ms;
    sensor.device.busy_until(until);
    auto opening = AnyCamera::open(sensor.device);
    ASSERT_TRUE(opening);
    EXPECT_EQ((*opening)->step().error().code, Errc::again);
    EXPECT_EQ(readiness(**opening).due, until);

    std::this_thread::sleep_until(until);
    EXPECT_EQ((*opening)->step().error().code, Errc::again); // the XML, then the camera on the next step
    EXPECT_LE(readiness(**opening).due, steady_clock::now());
    auto camera = (*opening)->step();
    ASSERT_TRUE(camera) << camera.error().code.message();
    EXPECT_EQ((*camera)->features().get<genapi::Integer>("Width")->get(), WIDTH);
}

TEST_F(AnyCameraVirtual, PushedFramesReachTheBuffers)
{
    ASSERT_TRUE(start_camera(*camera, buffers.spans));
    EXPECT_TRUE(sensor.device.acquiring());
    EXPECT_EQ(camera->features().get<genapi::Integer>("TLParamsLocked")->get(), 1);
    EXPECT_EQ(readiness(*camera).due, steady_clock::time_point::max());

    ASSERT_TRUE(sensor.push(7));
    EXPECT_LE(readiness(*camera).due, steady_clock::now());
    auto frame = next_frame(*camera, 1s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->block_id, 7u);
    EXPECT_EQ(frame->buffer.data(), buffers.storage[0].data());
    EXPECT_EQ(frame->size, static_cast<std::size_t>(WIDTH * HEIGHT));
    EXPECT_EQ(buffers.storage[0][0], 7);
    camera->stream()->queue(frame->buffer);

    ASSERT_TRUE(stop_camera(*camera));
    EXPECT_FALSE(sensor.device.acquiring());
    EXPECT_EQ(camera->features().get<genapi::Integer>("TLParamsLocked")->get(), 0);
    EXPECT_FALSE(sensor.push(8));
}

TEST_F(AnyCameraVirtual, ALostDeviceFailsWaitAndStep)
{
    ASSERT_TRUE(start_camera(*camera, buffers.spans));
    sensor.device.lose();
    EXPECT_LE(readiness(*camera).due, steady_clock::now());
    EXPECT_EQ(error_of(camera->step()), Errc::device_lost);
    EXPECT_EQ(error_of(camera->stream()->wait(0ns)), Errc::device_lost);
}

TEST_F(AnyCameraVirtual, ALostDeviceFailsItsRequests)
{
    Request width{camera->requests(), *camera->features().get("Width")};
    width.set<int64_t>(16, steady_clock::now() + 1s);
    sensor.device.lose();
    EXPECT_EQ(error_of(camera->step()), Errc::device_lost);
    EXPECT_EQ(width.status(), RequestStatus::failed);
    EXPECT_EQ(width.error(), Errc::device_lost);

    width.set<int64_t>(16, steady_clock::now() + 1s);
    EXPECT_EQ(width.status(), RequestStatus::failed);
    EXPECT_TRUE(camera->requests().empty());
}

TEST_F(AnyCameraVirtual, AbandonFailsTheRequests)
{
    Request width{camera->requests(), *camera->features().get("Width")};
    width.set<int64_t>(16, steady_clock::now() + 1s);
    camera->abandon();
    EXPECT_EQ(width.status(), RequestStatus::failed);
    EXPECT_EQ(width.error(), Errc::device_lost);
    ASSERT_TRUE(camera->step());
    EXPECT_EQ(sensor.width, WIDTH);
}

TEST_F(AnyCameraVirtual, ALostDeviceIsDueEvenWhenStopped)
{
    sensor.device.lose();
    EXPECT_LE(readiness(*camera).due, steady_clock::now());
    EXPECT_EQ(error_of(camera->step()), Errc::device_lost);
}

TEST_F(AnyCameraVirtual, ReopensOnAFreshDeviceAfterAbandon)
{
    ASSERT_TRUE(start_camera(*camera, buffers.spans));
    sensor.device.lose();
    camera->abandon();
    ASSERT_TRUE(stop_camera(*camera));
    EXPECT_EQ(camera->stream(), nullptr);
    camera.reset();

    Sensor fresh;
    auto reopened = open(fresh.device);
    ASSERT_NE(reopened, nullptr);
    Buffers again{2, WIDTH * HEIGHT};
    ASSERT_TRUE(start_camera(*reopened, again.spans));
    ASSERT_TRUE(fresh.push(1));
    auto frame = next_frame(*reopened, 1s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->buffer.data(), again.storage[0].data());
}

TEST_F(AnyCameraVirtual, StepRunsRequestsWhenTheDeviceAccepts)
{
    Request width{camera->requests(), *camera->features().get("Width")};
    auto const until = steady_clock::now() + 20ms;
    sensor.device.busy_until(until);
    width.set<int64_t>(16, steady_clock::now() + 1s);
    EXPECT_LE(readiness(*camera).due, steady_clock::now());
    ASSERT_TRUE(camera->step());
    EXPECT_EQ(width.status(), RequestStatus::queued);
    EXPECT_EQ(readiness(*camera).due, until);

    std::this_thread::sleep_until(until);
    ASSERT_TRUE(camera->step());
    EXPECT_EQ(width.status(), RequestStatus::done);
    EXPECT_EQ(sensor.width, 16);
    EXPECT_EQ(readiness(*camera).due, steady_clock::time_point::max());
}

TEST_F(AnyCameraVirtual, StartAndStopWaitWhileTheDeviceIsBusy)
{
    auto const until = steady_clock::now() + 20ms;
    sensor.device.busy_until(until);
    auto started = camera->start(buffers.spans);
    while (not started and readiness(*camera).due <= steady_clock::now())
    {
        started = camera->start(buffers.spans);
    }
    EXPECT_EQ(error_of(started), Errc::again);
    EXPECT_EQ(readiness(*camera).due, until);
    EXPECT_FALSE(sensor.device.acquiring());

    std::this_thread::sleep_until(until);
    ASSERT_TRUE(start_camera(*camera, buffers.spans));
    EXPECT_TRUE(sensor.device.acquiring());
    EXPECT_EQ(camera->features().get<genapi::Integer>("TLParamsLocked")->get(), 1);

    auto const later = steady_clock::now() + 20ms;
    sensor.device.busy_until(later);
    EXPECT_EQ(error_of(camera->stop()), Errc::again);
    EXPECT_EQ(readiness(*camera).due, later);
    ASSERT_TRUE(stop_camera(*camera));
    EXPECT_FALSE(sensor.device.acquiring());
}

TEST_F(AnyCameraVirtual, DestructionDoesNotWaitForABusyDevice)
{
    ASSERT_TRUE(start_camera(*camera, buffers.spans));
    sensor.device.busy_until(steady_clock::now() + 1h);
    auto const before = steady_clock::now();
    camera.reset();
    EXPECT_LT(steady_clock::now() - before, 100ms);
}
