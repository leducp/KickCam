#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <span>
#include <vector>

#include "CameraOpening.h"
#include "common/FakePlayerOne.h"
#include "common/FakeTouptek.h"
#include "common/FakeU3v.h"
#include "common/CameraHelpers.h"
#include "common/helpers.h"
#include "kickcam/Readiness.h"
#include "kickcam/Requests.h"
#include "kickcam/camera.h"
#include "playerone/CameraDevice.h"
#include "playerone/Model.h"
#include "playerone/Program.h"
#include "touptek/CameraDevice.h"
#include "touptek/Model.h"
#include "u3v/Descriptors.h"
#include "u3v/UsbDevice.h"
#include "uvc/v4l2/FakeDriver.h"
#include "uvc/v4l2/Node.h"
#include "finish.h"

using namespace kickcam;

namespace
{
    std::unique_ptr<AnyCamera> opened(std::unique_ptr<Opening<AnyCamera>> opening)
    {
        auto camera = tools::finish(*opening);
        EXPECT_TRUE(camera) << camera.error().code.message() << ' ' << camera.error().detail;
        if (not camera)
        {
            return nullptr;
        }
        return std::move(*camera);
    }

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

TEST(AnyCameraSpec, ReportsAMissingNodeAsLost)
{
    Error const missing = open_error("uvc:/dev/kickcam-no-such-node");
    EXPECT_EQ(missing.code, Errc::device_lost);
    EXPECT_EQ(missing.detail, "uvc:/dev/kickcam-no-such-node");
}

namespace
{
    class AnyCameraU3v : public testing::Test
    {
    protected:
        static constexpr uint64_t WIDTH = FakeU3v::FEATURES;
        static constexpr uint64_t TL_PARAMS_LOCKED = FakeU3v::FEATURES + 4 * 9;

        void SetUp() override
        {
            open(CameraOptions{});
        }

        void open(CameraOptions const& options)
        {
            camera.reset();
            auto owned = std::make_unique<FakeU3v>();
            fake = owned.get();
            u3v::Function const function = *u3v::parse_descriptors(fake->descriptors, 1);
            auto device = u3v::open_device(std::move(owned), function);
            ASSERT_TRUE(device);
            camera = opened(camera_opening(std::move(*device), options));
            ASSERT_NE(camera, nullptr);
        }

        FakeU3v* fake{nullptr};
        std::unique_ptr<AnyCamera> camera;
    };
}

TEST_F(AnyCameraU3v, StartLocksThenStreamsIntoTheBuffers)
{
    Buffers buffers{3, payload_size(*camera)};
    EXPECT_EQ(camera->stream(), nullptr);
    ASSERT_TRUE(start_camera(*camera, buffers.spans));
    ASSERT_NE(camera->stream(), nullptr);
    EXPECT_EQ(fake->value(TL_PARAMS_LOCKED, 4), 1u);
    EXPECT_EQ(fake->enables, 1);
    EXPECT_FALSE(readiness(*camera).fds.empty());

    auto frame = next_frame(*camera, 1s, [this] { fake->arrive(64); });
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->buffer.data(), buffers.storage[0].data());

    ASSERT_TRUE(stop_camera(*camera));
    EXPECT_EQ(camera->stream(), nullptr);
    EXPECT_EQ(fake->value(TL_PARAMS_LOCKED, 4), 0u);
    EXPECT_TRUE(readiness(*camera).fds.empty());
    EXPECT_TRUE(stop_camera(*camera));
}

TEST_F(AnyCameraU3v, StartsAgainAfterAStop)
{
    Buffers buffers{2, payload_size(*camera)};
    ASSERT_TRUE(start_camera(*camera, buffers.spans));
    ASSERT_TRUE(stop_camera(*camera));
    ASSERT_TRUE(camera->features().get<genapi::Integer>("Width")->set(320));
    Buffers smaller{2, payload_size(*camera)};
    ASSERT_TRUE(start_camera(*camera, smaller.spans));
    auto frame = next_frame(*camera, 1s, [this] { fake->arrive(64); });
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->width, 320u);
    EXPECT_EQ(frame->buffer.data(), smaller.storage[0].data());
}

TEST_F(AnyCameraU3v, AFailedStartLeavesTheCameraStoppedAndUnlocked)
{
    fake->answer = [](FakeU3v::Command const& command, std::vector<std::vector<uint8_t>>& replies)
    {
        if (command.address == FakeU3v::FEATURES + 4 * 5)
        {
            replies = {FakeU3v::ack(0x8006, 0x0803, command.id, {})};
        }
    };
    Buffers buffers{2, payload_size(*camera)};
    EXPECT_FALSE(start_camera(*camera, buffers.spans));
    EXPECT_EQ(camera->stream(), nullptr);
    EXPECT_EQ(fake->value(TL_PARAMS_LOCKED, 4), 0u);
}

TEST_F(AnyCameraU3v, AFailedCloseKeepsTheParametersLocked)
{
    Buffers buffers{2, payload_size(*camera)};
    ASSERT_TRUE(start_camera(*camera, buffers.spans));
    EXPECT_EQ(error_of(camera->stream()->wait(0ns)), Errc::timeout);
    ASSERT_GT(fake->in_flight(), 0u);
    fake->reap_error = std::make_error_code(std::errc::io_error);
    EXPECT_EQ(error_of(stop_camera(*camera)), std::errc::io_error);
    EXPECT_EQ(fake->value(TL_PARAMS_LOCKED, 4), 1u);

    fake->reap_error = {};
    ASSERT_TRUE(stop_camera(*camera));
    EXPECT_EQ(camera->stream(), nullptr);
    EXPECT_EQ(fake->value(TL_PARAMS_LOCKED, 4), 0u);
}

TEST_F(AnyCameraU3v, StreamOptionsReachTheStream)
{
    constexpr std::size_t IN_FLIGHT = 128 * 1024;
    CameraOptions options;
    options.u3v_stream = {IN_FLIGHT, 32 * 1024};
    open(options);
    Buffers buffers{2, payload_size(*camera)};
    ASSERT_TRUE(start_camera(*camera, buffers.spans));
    auto frame = next_frame(*camera, 1s, [this] { fake->arrive(64); });
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_GT(fake->peak_bytes, 0u);
    EXPECT_LE(fake->peak_bytes, IN_FLIGHT);
}

TEST_F(AnyCameraU3v, StepRunsTheRequestsReadinessAnnounces)
{
    EXPECT_EQ(readiness(*camera).due, steady_clock::time_point::max());
    Request width{camera->requests(), *camera->features().get("Width")};
    width.set<int64_t>(320, steady_clock::now() + 1s);
    EXPECT_LE(readiness(*camera).due, steady_clock::now());
    ASSERT_TRUE(camera->step());
    EXPECT_EQ(width.status(), RequestStatus::done);
    EXPECT_EQ(fake->value(WIDTH, 4), 320u);
    EXPECT_EQ(readiness(*camera).due, steady_clock::time_point::max());
}

TEST_F(AnyCameraU3v, AnAbandonedCameraClosesItsStreamWithoutWritingFeatures)
{
    Buffers buffers{2, payload_size(*camera)};
    ASSERT_TRUE(start_camera(*camera, buffers.spans));
    camera->abandon();
    ASSERT_TRUE(stop_camera(*camera));
    EXPECT_EQ(camera->stream(), nullptr);
    EXPECT_EQ(fake->value(TL_PARAMS_LOCKED, 4), 1u);
}

TEST(AnyCameraPlayerOne, OpensOnceTheSensorIsAwake)
{
    auto owned = std::make_unique<FakePlayerOne>();
    FakePlayerOne* fake = owned.get();
    auto const before = steady_clock::now();
    auto device = playerone::open_device(std::move(owned), playerone::SATURN_C_SQR, "Player One", "Saturn-C SQR");
    ASSERT_TRUE(device);
    auto opening = camera_opening(std::move(*device), CameraOptions{});
    auto const ready_at = opening->ready_at();
    EXPECT_GE(ready_at, before + playerone::POWER_UP_PAUSE);
    EXPECT_EQ(readiness(*opening).due, ready_at);

    std::unique_ptr<AnyCamera> camera;
    auto early = opening->step();
    if (early)
    {
        EXPECT_GE(steady_clock::now(), ready_at);
        camera = std::move(*early);
    }
    else
    {
        EXPECT_EQ(early.error().code, Errc::again);
        camera = opened(std::move(opening));
    }
    ASSERT_NE(camera, nullptr);
    ASSERT_TRUE(camera->features().get<genapi::Integer>("Width")->set(640));
    ASSERT_TRUE(camera->features().get<genapi::Integer>("Height")->set(480));
    Buffers buffers{2, payload_size(*camera)};
    ASSERT_TRUE(start_camera(*camera, buffers.spans));
    auto frame = next_frame(*camera, 2s, [fake] { fake->arrive(64); });
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
}

TEST(AnyCameraTouptek, StreamsOnceTheStartPausesAreOver)
{
    auto owned = std::make_unique<FakeTouptek>();
    FakeTouptek* fake = owned.get();
    auto device = touptek::open_device(std::move(owned), touptek::ALTAIR_178C3, "TP", "ALTAIR178C3");
    ASSERT_TRUE(device);
    auto camera = opened(camera_opening(std::move(*device), CameraOptions{}));
    ASSERT_NE(camera, nullptr);
    ASSERT_TRUE(camera->features().get<genapi::Integer>("Width")->set(640));
    ASSERT_TRUE(camera->features().get<genapi::Integer>("Height")->set(480));
    Buffers buffers{2, payload_size(*camera)};
    ASSERT_TRUE(start_camera(*camera, buffers.spans));
    EXPECT_GT(readiness(*camera).due, steady_clock::now());
    auto frame = next_frame(*camera, 2s, [fake] { fake->arrive(64); });
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
}

namespace
{
    class AnyCameraUvc : public testing::Test
    {
    protected:
        void SetUp() override
        {
            uvc::v4l2::fake_driver = &fake;
            std::unique_ptr<uvc::Device> node = std::make_unique<uvc::v4l2::Node>(fake.fd, uvc::Model{}, std::vector<uint32_t>{});
            camera = opened(camera_opening(std::move(node), CameraOptions{}));
            ASSERT_NE(camera, nullptr);
        }

        void TearDown() override
        {
            camera.reset();
            uvc::v4l2::fake_driver = nullptr;
        }

        uvc::v4l2::FakeDriver fake;
        std::unique_ptr<AnyCamera> camera;
    };
}

TEST_F(AnyCameraUvc, StreamsWithoutATransportLock)
{
    Buffers buffers{2, payload_size(*camera)};
    ASSERT_TRUE(start_camera(*camera, buffers.spans));
    EXPECT_TRUE(fake.streaming);
    auto frame = next_frame(*camera, 1s, [this] { fake.capture(); });
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->buffer.data(), buffers.storage[0].data());
    ASSERT_TRUE(stop_camera(*camera));
    EXPECT_FALSE(fake.streaming);
}

TEST_F(AnyCameraUvc, AFailedAcquisitionStartLeavesTheCameraStopped)
{
    fake.streamon_error = EIO;
    Buffers buffers{2, payload_size(*camera)};
    EXPECT_FALSE(start_camera(*camera, buffers.spans));
    EXPECT_EQ(camera->stream(), nullptr);
    Buffers again{2, payload_size(*camera)};
    EXPECT_TRUE(start_camera(*camera, again.spans));
}

TEST_F(AnyCameraUvc, DestructionStopsTheAcquisition)
{
    Buffers buffers{2, payload_size(*camera)};
    ASSERT_TRUE(start_camera(*camera, buffers.spans));
    camera.reset();
    EXPECT_FALSE(fake.streaming);
}
