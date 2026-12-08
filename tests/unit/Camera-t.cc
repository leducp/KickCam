#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <span>
#include <thread>
#include <vector>

#include "CameraOpening.h"
#include "common/FakePlayerOne.h"
#include "common/FakeTouptek.h"
#include "common/FakeU3v.h"
#include "common/helpers.h"
#include "kickcam/Readiness.h"
#include "kickcam/Requests.h"
#include "kickcam/camera.h"
#include "playerone/CameraDevice.h"
#include "playerone/Model.h"
#include "touptek/CameraDevice.h"
#include "touptek/Model.h"
#include "u3v/Descriptors.h"
#include "u3v/UsbDevice.h"
#include "uvc/v4l2/FakeDriver.h"
#include "uvc/v4l2/Node.h"

using namespace kickcam;

static_assert(Waitable<AnyCamera>);
static_assert(Waitable<Opening<AnyCamera, Error>>);

namespace
{
    std::unique_ptr<AnyCamera> finish(std::unique_ptr<Opening<AnyCamera, Error>> opening)
    {
        while (true)
        {
            auto camera = opening->step();
            if (camera)
            {
                return std::move(*camera);
            }
            if (camera.error().code != Errc::busy)
            {
                ADD_FAILURE() << camera.error().code.message() << ' ' << camera.error().detail;
                return nullptr;
            }
            std::this_thread::sleep_until(opening->ready_at());
        }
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

    struct Buffers
    {
        Buffers(std::size_t count, std::size_t size)
            : storage(count, std::vector<uint8_t>(size))
        {
            for (auto& buffer : storage)
            {
                spans.push_back(buffer);
            }
        }

        std::vector<std::vector<uint8_t>> storage;
        std::vector<std::span<uint8_t>> spans;
    };

    std::size_t payload(AnyCamera& camera)
    {
        return static_cast<std::size_t>(camera.features().get<genapi::Integer>("PayloadSize")->get().value());
    }

    // Takes the next frame, waiting on the camera's readiness.
    result<Frame> next_frame(AnyCamera& camera, nanoseconds timeout, std::function<void()> const& arrive = {})
    {
        auto const deadline = steady_clock::now() + timeout;
        std::array<bool, 1> ready{};
        while (steady_clock::now() < deadline)
        {
            if (arrive)
            {
                arrive();
            }
            std::array const set{readiness(camera)};
            // A partial transfer leaves the descriptor quiet: feed packets again soon.
            if (auto waited = wait_any(set, ready, std::min(deadline, steady_clock::now() + 1ms)); not waited)
            {
                return std::unexpected(waited.error());
            }
            if (not ready[0])
            {
                continue;
            }
            if (auto stepped = camera.step(); not stepped)
            {
                return std::unexpected(stepped.error());
            }
            auto frame = camera.stream()->wait(0ns);
            if (frame or frame.error() != Errc::timeout)
            {
                return frame;
            }
        }
        return make_unexpected(Errc::timeout);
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
            auto owned = std::make_unique<FakeU3v>();
            fake = owned.get();
            u3v::Function const function = *u3v::parse_descriptors(fake->descriptors, 1);
            auto device = u3v::open_device(std::move(owned), function);
            ASSERT_TRUE(device);
            camera = finish(camera_opening(std::move(*device), CameraOptions{}));
            ASSERT_NE(camera, nullptr);
        }

        FakeU3v* fake{nullptr};
        std::unique_ptr<AnyCamera> camera;
    };
}

TEST_F(AnyCameraU3v, StartLocksThenStreamsIntoTheBuffers)
{
    Buffers buffers{3, payload(*camera)};
    EXPECT_EQ(camera->stream(), nullptr);
    ASSERT_TRUE(camera->start(buffers.spans));
    ASSERT_NE(camera->stream(), nullptr);
    EXPECT_EQ(fake->value(TL_PARAMS_LOCKED, 4), 1u);
    EXPECT_EQ(fake->enables, 1);
    EXPECT_FALSE(readiness(*camera).fds.empty());

    auto frame = next_frame(*camera, 1s, [this] { fake->arrive(64); });
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->buffer.data(), buffers.storage[0].data());

    ASSERT_TRUE(camera->stop());
    EXPECT_EQ(camera->stream(), nullptr);
    EXPECT_EQ(fake->value(TL_PARAMS_LOCKED, 4), 0u);
    EXPECT_TRUE(readiness(*camera).fds.empty());
    EXPECT_TRUE(camera->stop());
}

TEST_F(AnyCameraU3v, StartsAgainAfterAStop)
{
    Buffers buffers{2, payload(*camera)};
    ASSERT_TRUE(camera->start(buffers.spans));
    ASSERT_TRUE(camera->stop());
    ASSERT_TRUE(camera->features().get<genapi::Integer>("Width")->set(320));
    Buffers smaller{2, payload(*camera)};
    ASSERT_TRUE(camera->start(smaller.spans));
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
    Buffers buffers{2, payload(*camera)};
    EXPECT_FALSE(camera->start(buffers.spans));
    EXPECT_EQ(camera->stream(), nullptr);
    EXPECT_EQ(fake->value(TL_PARAMS_LOCKED, 4), 0u);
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
    Buffers buffers{2, payload(*camera)};
    ASSERT_TRUE(camera->start(buffers.spans));
    camera->abandon();
    ASSERT_TRUE(camera->stop());
    EXPECT_EQ(camera->stream(), nullptr);
    EXPECT_EQ(fake->value(TL_PARAMS_LOCKED, 4), 1u);
}

TEST(AnyCameraPlayerOne, OpensOnceTheSensorIsAwake)
{
    auto owned = std::make_unique<FakePlayerOne>();
    FakePlayerOne* fake = owned.get();
    auto device = playerone::open_device(std::move(owned), playerone::SATURN_C_SQR, "Player One", "Saturn-C SQR");
    ASSERT_TRUE(device);
    auto opening = camera_opening(std::move(*device), CameraOptions{});
    auto const ready_at = opening->ready_at();
    EXPECT_GT(ready_at, steady_clock::now());
    EXPECT_EQ(readiness(*opening).due, ready_at);
    EXPECT_EQ(opening->step().error().code, Errc::busy);

    auto camera = finish(std::move(opening));
    ASSERT_NE(camera, nullptr);
    ASSERT_TRUE(camera->features().get<genapi::Integer>("Width")->set(640));
    ASSERT_TRUE(camera->features().get<genapi::Integer>("Height")->set(480));
    Buffers buffers{2, payload(*camera)};
    ASSERT_TRUE(camera->start(buffers.spans));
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
    auto camera = finish(camera_opening(std::move(*device), CameraOptions{}));
    ASSERT_NE(camera, nullptr);
    ASSERT_TRUE(camera->features().get<genapi::Integer>("Width")->set(640));
    ASSERT_TRUE(camera->features().get<genapi::Integer>("Height")->set(480));
    Buffers buffers{2, payload(*camera)};
    ASSERT_TRUE(camera->start(buffers.spans));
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
            camera = finish(camera_opening(std::move(node), CameraOptions{}));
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
    Buffers buffers{2, payload(*camera)};
    ASSERT_TRUE(camera->start(buffers.spans));
    EXPECT_TRUE(fake.streaming);
    auto frame = next_frame(*camera, 1s, [this] { fake.capture(); });
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->buffer.data(), buffers.storage[0].data());
    ASSERT_TRUE(camera->stop());
    EXPECT_FALSE(fake.streaming);
}

TEST_F(AnyCameraUvc, AFailedAcquisitionStartLeavesTheCameraStopped)
{
    fake.streamon_error = EIO;
    Buffers buffers{2, payload(*camera)};
    EXPECT_FALSE(camera->start(buffers.spans));
    EXPECT_EQ(camera->stream(), nullptr);
    Buffers again{2, payload(*camera)};
    EXPECT_TRUE(camera->start(again.spans));
}

TEST_F(AnyCameraUvc, DestructionStopsTheAcquisition)
{
    Buffers buffers{2, payload(*camera)};
    ASSERT_TRUE(camera->start(buffers.spans));
    camera.reset();
    EXPECT_FALSE(fake.streaming);
}
