#include <gtest/gtest.h>

#include <algorithm>
#include <format>
#include <string>
#include <thread>
#include <vector>

#include "kickcam/Discovery.h"
#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/realsense/Calibration.h"
#include "kickcam/realsense/Camera.h"
#include "kickcam/realsense/Stream.h"
#include "Listing.h"
#include "common/helpers.h"
#include "finish.h"

using namespace kickcam;
using namespace kickcam::genapi;

static_assert(Waitable<realsense::Stream>);

namespace
{
    // The D455 can report busy for about 100 ms after a setting change by any process.
    constexpr nanoseconds BUSY_RETRIES_FOR = 5s;

    // The D455 returns not_available for DeviceTemperature while the reading is invalid.
    void drop_invalid_temperature(Reads& reads)
    {
        std::string const absent = std::string{"DeviceTemperature: "} + std::error_code{Errc::not_available}.message();
        std::erase(reads.failed, absent);
    }

    bool only_busy(Reads const& reads)
    {
        std::string const busy = std::error_code{Errc::busy}.message();
        return std::ranges::all_of(reads.failed, [&](std::string const& failure) { return failure.ends_with(busy); });
    }

    result<realsense::Calibration> calibration_of(realsense::Device& device)
    {
        auto const deadline = steady_clock::now() + BUSY_RETRIES_FOR;
        auto calibration = device.calibration();
        while (not calibration and calibration.error() == Errc::busy and steady_clock::now() < deadline)
        {
            std::this_thread::sleep_until(std::max(device.ready_at(), steady_clock::now() + 1ms));
            calibration = device.calibration();
        }
        return calibration;
    }

    result<realsense::Camera> open_camera(std::string const& id)
    {
        auto device = tools::finish(realsense::Device::open(id), BUSY_RETRIES_FOR);
        if (not device)
        {
            return std::unexpected(Error{device.error()});
        }
        auto camera = tools::finish(*realsense::Camera::opening(std::move(*device)));
        if (not camera)
        {
            return std::unexpected(camera.error());
        }
        return std::move(**camera);
    }

    // Every UVC source, the RealSense ones under realsense: specs.
    std::vector<Discovered> listed()
    {
        auto found = uvc::discover();
        EXPECT_TRUE(found) << found.error().message();
        if (not found)
        {
            return {};
        }
        realsense::claim(*found);
        return *found;
    }

    std::vector<Discovered> sources()
    {
        std::vector<Discovered> claimed;
        for (Discovered& source : listed())
        {
            if (source.spec.starts_with("realsense:"))
            {
                claimed.push_back(std::move(source));
            }
        }
        return claimed;
    }
}

TEST(RealSenseCamera, EverySourceReadsEveryFeature)
{
    auto const found = sources();
    if (found.empty())
    {
        GTEST_SKIP() << "no RealSense";
    }
    int emitters = 0;
    for (Discovered const& source : found)
    {
        SCOPED_TRACE(std::format("{} ({} on {})", source.spec, source.source, source.location));
        EXPECT_TRUE(source.source == "Depth" or source.source == "Infrared" or source.source == "Color");
        auto camera = open_camera(node_of(source));
        auto const deadline = steady_clock::now() + BUSY_RETRIES_FOR;
        ASSERT_TRUE(camera) << camera.error().code.message() << '\n' << camera.error().detail;
        Reads reads = read_all(camera->features());
        drop_invalid_temperature(reads);
        while (not reads.failed.empty() and only_busy(reads) and steady_clock::now() < deadline)
        {
            std::this_thread::sleep_for(50ms);
            reads = read_all(camera->features());
            drop_invalid_temperature(reads);
        }
        EXPECT_TRUE(reads.failed.empty()) << testing::PrintToString(reads.failed);
        if (camera->features().get<Enumeration>("EmitterMode") != nullptr)
        {
            ++emitters;
            EXPECT_NE(camera->features().get<Float>("ExposureTime"), nullptr);
        }
    }
    EXPECT_GE(emitters, 2);
}

TEST(RealSenseCamera, DepthSourceStreamsWithMetadata)
{
    auto const found = sources();
    auto const depth = std::ranges::find_if(found, [](Discovered const& source) { return source.source == "Depth"; });
    if (depth == found.end())
    {
        GTEST_SKIP() << "no RealSense";
    }
    auto camera = open_camera(node_of(*depth));
    ASSERT_TRUE(camera);
    auto stream = realsense::Stream::open(camera->device());
    if (not stream and stream.error() == Errc::access_denied)
    {
        GTEST_SKIP() << "another application streams from " << depth->spec;
    }
    ASSERT_TRUE(stream) << stream.error().message();
    auto payload = camera->features().get<Integer>("PayloadSize")->get();
    ASSERT_TRUE(payload);
    std::vector<uint8_t> buffer(static_cast<std::size_t>(*payload));
    (*stream)->queue(buffer);
    ASSERT_TRUE(camera->features().get<Command>("AcquisitionStart")->execute());
    auto frame = wait_ready(**stream, 3s);
    EXPECT_TRUE(camera->features().get<Command>("AcquisitionStop")->execute());
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_TRUE(frame->status == FrameStatus::complete or frame->status == FrameStatus::missing_packets);
    EXPECT_GT(frame->size, 0u);

    auto metadata = (*stream)->metadata(frame->block_id);
    ASSERT_TRUE(metadata) << metadata.error().message();
    EXPECT_EQ(metadata->block_id, frame->block_id);
    EXPECT_EQ(frame->device_timestamp, microseconds{metadata->pts_us});
    EXPECT_NE(frame->capture_timestamp, steady_clock::time_point{});
    EXPECT_LE(frame->capture_timestamp, frame->host_timestamp);
    EXPECT_NE(metadata->depth.flags, 0u);
    EXPECT_EQ(metadata->configuration.width, frame->width);
    EXPECT_EQ(error_of((*stream)->metadata(frame->block_id + 100)), Errc::not_available);

    // Acquisition restarts block IDs. Metadata from the first run must stay with that run.
    (*stream)->queue(frame->buffer);
    ASSERT_TRUE(camera->features().get<Command>("AcquisitionStart")->execute());
    auto again = (*stream)->wait(3s);
    EXPECT_TRUE(camera->features().get<Command>("AcquisitionStop")->execute());
    ASSERT_TRUE(again) << again.error().message();
    auto restarted = (*stream)->metadata(again->block_id);
    ASSERT_TRUE(restarted) << restarted.error().message();
    EXPECT_GT(again->device_timestamp, frame->device_timestamp);
    EXPECT_EQ(again->device_timestamp, microseconds{restarted->pts_us});
}

TEST(RealSenseCamera, DepthSourceHasItsCalibration)
{
    auto const found = sources();
    auto const depth = std::ranges::find_if(found, [](Discovered const& source) { return source.source == "Depth"; });
    if (depth == found.end())
    {
        GTEST_SKIP() << "no RealSense";
    }
    auto camera = open_camera(node_of(*depth));
    ASSERT_TRUE(camera);
    NodeMap& map = camera->features();
    ASSERT_NE(map.get<Float>("Scan3dFocalLength"), nullptr);
    EXPECT_GT(map.get<Float>("Scan3dFocalLength")->get().value_or(0.0), 0.0);
    EXPECT_GT(map.get<Float>("Scan3dBaseline")->get().value_or(0.0), 0.0);
    EXPECT_FALSE(map.get<String>("DeviceFirmwareVersion")->get().value_or("").empty());
    EXPECT_TRUE(camera->device().monitor_status());

    auto calibration = calibration_of(camera->device());
    ASSERT_TRUE(calibration) << calibration.error().message();
    EXPECT_GT(calibration->depth_units, 0.0f);
    EXPECT_GT(calibration->baseline, 0.0f);
    EXPECT_FALSE(calibration->depth.empty());
    EXPECT_TRUE(calibration->color.empty());
    EXPECT_FALSE(calibration->firmware.empty());

    auto const color = std::ranges::find_if(found, [](Discovered const& source) { return source.source == "Color"; });
    ASSERT_NE(color, found.end());
    auto color_camera = open_camera(node_of(*color));
    ASSERT_TRUE(color_camera);
    auto color_calibration = calibration_of(color_camera->device());
    ASSERT_TRUE(color_calibration) << color_calibration.error().message();
    EXPECT_FALSE(color_calibration->color.empty());
}

TEST(RealSenseCamera, OtherSourcesAreNotClaimed)
{
    for (Discovered const& source : listed())
    {
        std::string const node = node_of(source);
        if (source.spec.starts_with("realsense:"))
        {
            auto found = find(node, 0ms);
            ASSERT_TRUE(found) << found.error().message();
            EXPECT_EQ(found->spec, source.spec);
        }
        else
        {
            EXPECT_EQ(error_of(realsense::Device::open(node)), Errc::not_available) << node;
        }
    }
    EXPECT_EQ(error_of(realsense::Device::open("/dev/null")), Errc::not_available);
}
