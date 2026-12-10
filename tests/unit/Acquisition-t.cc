#include <gtest/gtest.h>

#include <array>
#include <string>
#include <thread>
#include <vector>

#include "common/helpers.h"
#include "kickcam/Acquisition.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/Readiness.h"
#include "kickcam/VirtualDevice.h"

using namespace kickcam;

static_assert(Waitable<Acquisition>);

namespace
{
    using State = Acquisition::State;

    constexpr int64_t HEIGHT = 4;
    constexpr nanoseconds BUSY = 20ms;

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
            device.add({.name = "Gain", .kind = FeatureKind::integer, .category = "AnalogControl", .min = "0", .max = "10",
                        .get = [this]() -> result<int64_t> { return gain; },
                        .set = [this](int64_t value) -> result<void>
                        {
                            if (refusals > 0)
                            {
                                --refusals;
                                device.busy_until(steady_clock::now() + BUSY);
                                return make_unexpected(Errc::busy);
                            }
                            gain = value;
                            return {};
                        }});
            device.add({.name = "DeviceUserID", .kind = FeatureKind::string, .category = "DeviceControl", .constant = "sensor"});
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

        int64_t width{8};
        int64_t gain{0};
        int refusals{0};
        VirtualDevice device{"Simulated sensor"};
    };

    Acquisition open(Sensor& sensor, std::vector<Setting> settings)
    {
        auto opened = Acquisition::open(AnyCamera::open(sensor.device), std::move(settings), {.buffers = 2});
        EXPECT_TRUE(opened);
        return std::move(*opened);
    }

    // Steps when ready until the state is reached or a step fails other than with Errc::again.
    result<void> step_until(Acquisition& acquisition, State wanted)
    {
        auto const deadline = steady_clock::now() + 1s;
        result<void> stepped = make_unexpected(Errc::again);
        std::array<bool, 1> ready{};
        while (acquisition.state() != wanted)
        {
            std::array const set{readiness(acquisition)};
            if (not wait_any(set, ready, deadline) or steady_clock::now() >= deadline)
            {
                return make_unexpected(Errc::timeout);
            }
            stepped = acquisition.step();
            if (not stepped and stepped.error() != Errc::again)
            {
                return stepped;
            }
        }
        return stepped;
    }
}

TEST(Acquisition, RunsFromOpenToFrames)
{
    Sensor sensor;
    Acquisition acquisition = open(sensor, {{"Width", "16"}, {"Gain", "3"}});
    EXPECT_EQ(acquisition.state(), State::opening);
    EXPECT_EQ(acquisition.camera(), nullptr);

    EXPECT_EQ(error_of(acquisition.step()), Errc::again);
    EXPECT_EQ(acquisition.state(), State::configuring);
    ASSERT_NE(acquisition.camera(), nullptr);
    EXPECT_EQ(error_of(acquisition.step()), Errc::again);
    EXPECT_EQ(sensor.width, 16);
    EXPECT_EQ(sensor.gain, 0);
    EXPECT_EQ(error_of(acquisition.step()), Errc::again);
    EXPECT_EQ(sensor.gain, 3);
    EXPECT_EQ(acquisition.state(), State::configured);
    EXPECT_FALSE(sensor.device.acquiring());
    EXPECT_EQ(acquisition.stream(), nullptr);
    EXPECT_TRUE(acquisition.buffers().empty());

    ASSERT_TRUE(step_until(acquisition, State::streaming));
    EXPECT_TRUE(sensor.device.acquiring());
    ASSERT_NE(acquisition.stream(), nullptr);
    ASSERT_TRUE(sensor.push(5));
    EXPECT_LE(readiness(acquisition).due, steady_clock::now());
    auto frame = acquisition.stream()->wait(0ns);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->block_id, 5u);
    EXPECT_EQ(frame->size, 16u * HEIGHT);
    EXPECT_EQ(frame->buffer.size(), 16u * HEIGHT);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(frame->buffer.data()) % PAGE_ALIGNMENT, 0u);
    ASSERT_EQ(acquisition.buffers().size(), 2u);
    EXPECT_EQ(acquisition.buffers()[0].size(), 16u * HEIGHT);
    EXPECT_EQ(frame->buffer.data(), acquisition.buffers()[0].data());
    acquisition.stream()->queue(frame->buffer);
    EXPECT_TRUE(acquisition.step());
}

TEST(Acquisition, WritesAStringSetting)
{
    Sensor sensor;
    Acquisition acquisition = open(sensor, {{"DeviceUserID", "left"}});
    ASSERT_EQ(error_of(step_until(acquisition, State::configured)), Errc::again);
    EXPECT_EQ(acquisition.camera()->features().get<genapi::String>("DeviceUserID")->get(), "left");
}

TEST(Acquisition, TheGeometryCanBeCheckedBeforeStarting)
{
    Sensor sensor;
    {
        Acquisition acquisition = open(sensor, {{"Width", "32"}});
        ASSERT_EQ(error_of(step_until(acquisition, State::configured)), Errc::again);
        EXPECT_EQ(acquisition.camera()->features().get<genapi::Integer>("Width")->get(), 32);
        EXPECT_LE(readiness(acquisition).due, steady_clock::now());
    }
    EXPECT_FALSE(sensor.device.acquiring());

    Acquisition acquisition = open(sensor, {});
    ASSERT_EQ(error_of(step_until(acquisition, State::configured)), Errc::again);
    EXPECT_EQ(error_of(acquisition.step()), Errc::again);
    EXPECT_EQ(acquisition.state(), State::starting);
}

TEST(Acquisition, ABusyDeviceDelaysTheOpenAndASetting)
{
    Sensor sensor;
    auto const until = steady_clock::now() + BUSY;
    sensor.device.busy_until(until);
    Acquisition acquisition = open(sensor, {{"Gain", "4"}});
    EXPECT_EQ(error_of(acquisition.step()), Errc::again);
    EXPECT_EQ(acquisition.state(), State::opening);
    EXPECT_EQ(readiness(acquisition).due, until);

    std::this_thread::sleep_until(until);
    ASSERT_EQ(error_of(step_until(acquisition, State::configuring)), Errc::again);
    sensor.refusals = 1;
    EXPECT_EQ(error_of(acquisition.step()), Errc::again);
    EXPECT_EQ(acquisition.state(), State::configuring);
    EXPECT_GT(readiness(acquisition).due, steady_clock::now());

    ASSERT_TRUE(step_until(acquisition, State::streaming));
    EXPECT_EQ(sensor.gain, 4);
}

TEST(Acquisition, ARefusedSettingIsFinal)
{
    Sensor sensor;
    Acquisition acquisition = open(sensor, {{"Width", "1000"}, {"Gain", "1"}});
    auto failed = step_until(acquisition, State::streaming);
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error(), Errc::out_of_range);
    EXPECT_TRUE(failed.error().detail.starts_with("Width=1000: ")) << failed.error().detail;
    EXPECT_EQ(acquisition.state(), State::failed);
    EXPECT_NE(acquisition.camera(), nullptr);
    EXPECT_EQ(readiness(acquisition).due, steady_clock::time_point::max());
    EXPECT_EQ(error_of(acquisition.step()), Errc::out_of_range);
    EXPECT_EQ(sensor.gain, 0);
}

TEST(Acquisition, ASettingItCannotSubmitIsFinal)
{
    Sensor sensor;
    Acquisition absent = open(sensor, {{"Exposure", "1"}});
    EXPECT_EQ(error_of(step_until(absent, State::streaming)), Errc::not_available);

    Sensor other;
    Acquisition text = open(other, {{"Gain", "high"}});
    auto failed = step_until(text, State::streaming);
    EXPECT_EQ(error_of(failed), Errc::invalid_value);
    EXPECT_EQ(text.state(), State::failed);
}

TEST(Acquisition, ALostDeviceIsFinal)
{
    Sensor sensor;
    Acquisition acquisition = open(sensor, {});
    ASSERT_TRUE(step_until(acquisition, State::streaming));
    sensor.device.lose();
    EXPECT_LE(readiness(acquisition).due, steady_clock::now());
    EXPECT_EQ(error_of(acquisition.step()), Errc::device_lost);
    EXPECT_EQ(acquisition.state(), State::failed);
    EXPECT_EQ(acquisition.stream(), nullptr);
    EXPECT_EQ(error_of(acquisition.step()), Errc::device_lost);
}

TEST(Acquisition, RefusesNoBuffersAndPassesOpenErrorsThrough)
{
    Sensor sensor;
    EXPECT_EQ(error_of(Acquisition::open(AnyCamera::open(sensor.device), {}, {.buffers = 0})), Errc::out_of_range);
    EXPECT_EQ(error_of(Acquisition::open("ftp:camera", {})), Errc::invalid_parameter);
}
