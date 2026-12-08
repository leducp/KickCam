#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include <linux/videodev2.h>
#include <unistd.h>

#include <optional>
#include <thread>

#include "kickcam/genapi/NodeMap.h"
#include "realsense/Source.h"
#include "uvc/Registers.h"
#include "uvc/helpers.h"
#include "uvc/v4l2/FakeDriver.h"
#include "FakeMonitor.h"
#include "FakeXu.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::genapi;
using namespace kickcam::realsense;
using testing::ElementsAre;

namespace
{
    struct Streaming : uvc::v4l2::Acquisition
    {
        result<void> start() override
        {
            return {};
        }

        result<void> stop() override
        {
            return {};
        }

        bool streaming() const override
        {
            return true;
        }

        bool holds_buffers() const override
        {
            return true;
        }
    };

    struct Stopped : uvc::v4l2::Acquisition
    {
        result<void> start() override
        {
            ++starts;
            return {};
        }

        result<void> stop() override
        {
            return {};
        }

        bool streaming() const override
        {
            return false;
        }

        bool holds_buffers() const override
        {
            return false;
        }

        int starts{0};
    };

    std::array<uint8_t, 4> const START{1, 0, 0, 0};
}

class RealSenseSource : public testing::Test
{
protected:
    void SetUp() override
    {
        uvc::v4l2::fake_driver = &fake;
    }

    void TearDown() override
    {
        map.reset();
        source.reset();
        uvc::v4l2::fake_driver = nullptr;
    }

    void create(Role role, uvc::Model model = uvc::d455_depth(), uvc::v4l2::Driver driver = uvc::v4l2::Driver::other)
    {
        std::vector<uint32_t> ids(model.controls.size(), V4L2_CID_GAIN);
        source.emplace(uvc::v4l2::Queried{fake.fd, std::move(model), std::move(ids), driver}, xu.query(),
                       monitor.query(), ::dup(lock.fd()), role);
    }

    int finish()
    {
        int calls = 1;
        auto done = source->finish();
        while (not done and done.error() == Errc::busy and calls < 10)
        {
            std::this_thread::sleep_until(source->ready_at());
            done = source->finish();
            ++calls;
        }
        EXPECT_TRUE(done) << done.error().message();
        return calls;
    }

    void parse()
    {
        auto xml = source->xml();
        ASSERT_TRUE(xml);
        auto parsed = NodeMap::parse(*xml, *source);
        ASSERT_TRUE(parsed) << parsed.error().message();
        map.emplace(std::move(*parsed));
    }

    void open(Role role, uvc::Model model = uvc::d455_depth(), uvc::v4l2::Driver driver = uvc::v4l2::Driver::other)
    {
        create(role, std::move(model), driver);
        finish();
        parse();
    }

    uvc::v4l2::FakeDriver fake;
    TemporaryFile lock;
    FakeXu xu = d455();
    FakeMonitor monitor;
    std::optional<Source> source;
    std::optional<NodeMap> map;
};

TEST_F(RealSenseSource, DepthSourceShowsWhatTheMonitorTold)
{
    open(Role::depth);
    EXPECT_TRUE(source->monitor_status());
    EXPECT_THAT(monitor.opcodes, ElementsAre(opcode::GVD, opcode::GETINTCAL, opcode::UAMG, opcode::GETINTCAL));
    EXPECT_EQ(map->get<String>("DeviceFirmwareVersion")->get(), "5.17.0.10");
    EXPECT_FLOAT_EQ(map->get<Float>("Scan3dBaseline")->get().value_or(0.0), 0.095f);
    EXPECT_EQ(map->get<Float>("Scan3dCoordinateScale")->get(), 1.0);
    EXPECT_EQ(map->get<Enumeration>("EmitterMode")->get(), "Laser");
    EXPECT_EQ(map->get<Float>("DeviceTemperature")->get(), 23.0);
}

TEST_F(RealSenseSource, AStartOfAStoppedDepthSourceReadsItsDepthCalibrationAgain)
{
    open(Role::depth);
    monitor.opcodes.clear();
    monitor.coefficients = depth_table(-96.0f);
    uint64_t const start = source->node().registers().address("AcquisitionStart");
    EXPECT_EQ(error_of(source->write(start, std::span{START}.first(2))), Errc::invalid_address);
    EXPECT_TRUE(monitor.opcodes.empty());

    EXPECT_TRUE(source->write(source->node().registers().address("TLParamsLocked"), START));
    EXPECT_EQ(error_of(source->write(start, START)), Errc::not_available);
    EXPECT_THAT(monitor.opcodes, ElementsAre(opcode::GETINTCAL, opcode::UAMG));
    EXPECT_FLOAT_EQ(map->get<Float>("Scan3dBaseline")->get().value_or(0.0), 0.096f);

    monitor.opcodes.clear();
    Streaming streaming;
    source->node().attach(&streaming);
    EXPECT_TRUE(source->write(start, START));
    source->node().attach(nullptr);
    EXPECT_TRUE(monitor.opcodes.empty());

    monitor.failure = std::make_error_code(std::errc::io_error);
    monitor.coefficients = depth_table(-97.0f);
    EXPECT_EQ(error_of(source->write(start, START)), Errc::not_available);
    EXPECT_FLOAT_EQ(map->get<Float>("Scan3dBaseline")->get().value_or(0.0), 0.096f);
}

TEST_F(RealSenseSource, MonitorFailureAtOpenIsKept)
{
    monitor.failure = std::make_error_code(std::errc::io_error);
    open(Role::depth);
    EXPECT_EQ(error_of(source->monitor_status()), std::errc::io_error);
    EXPECT_EQ(map->get("DeviceFirmwareVersion"), nullptr);
    EXPECT_EQ(map->get("Scan3dControl"), nullptr);
    EXPECT_NE(map->get("EmitterMode"), nullptr);
}

TEST_F(RealSenseSource, OnlyTheColorSourceGetsColorIntrinsics)
{
    open(Role::depth);
    auto depth = source->calibration();
    ASSERT_TRUE(depth);
    EXPECT_TRUE(depth->color.empty());
    EXPECT_FLOAT_EQ(depth->baseline, 0.095f);
    EXPECT_EQ(depth->firmware, "5.17.0.10");

    source.reset();
    open(Role::color);
    EXPECT_EQ(map->get("Scan3dControl"), nullptr);
    auto color = source->calibration();
    ASSERT_TRUE(color);
    ASSERT_EQ(color->color.size(), uvc::frame_sizes(source->node().model()).size());
    EXPECT_EQ(color->color.front().width, 256u);
}

TEST_F(RealSenseSource, ABusyMonitorFailsTheStartBeforeItStarts)
{
    open(Role::depth);
    Stopped stopped;
    source->node().attach(&stopped);
    uint64_t const start = source->node().registers().address("AcquisitionStart");
    monitor.busy_after_set = 1;
    monitor.opcodes.clear();
    monitor.coefficients = depth_table(-96.0f);
    auto const before = steady_clock::now();
    EXPECT_EQ(error_of(source->write(start, START)), Errc::busy);
    EXPECT_GE(source->ready_at(), before + 60ms);
    EXPECT_EQ(error_of(source->write(start, START)), Errc::busy);
    EXPECT_EQ(stopped.starts, 0);
    EXPECT_TRUE(source->write(start, START));
    EXPECT_EQ(stopped.starts, 1);
    EXPECT_THAT(monitor.opcodes, ElementsAre(opcode::GETINTCAL, opcode::UAMG));
    EXPECT_FLOAT_EQ(map->get<Float>("Scan3dBaseline")->get().value_or(0.0), 0.096f);
    source->node().attach(nullptr);
}

TEST_F(RealSenseSource, ABusyCalibrationReadResumesWhereItStopped)
{
    open(Role::depth);
    monitor.busy_after_set = 1;
    monitor.opcodes.clear();
    int calls = 1;
    auto calibration = source->calibration();
    while (not calibration and calibration.error() == Errc::busy and calls < 10)
    {
        calibration = source->calibration();
        ++calls;
    }
    ASSERT_TRUE(calibration) << calibration.error().message();
    EXPECT_EQ(calls, 5);
    EXPECT_THAT(monitor.opcodes, ElementsAre(opcode::GVD, opcode::GETINTCAL, opcode::UAMG, opcode::GETINTCAL));

    monitor.opcodes.clear();
    monitor.busy_after_set = 0;
    EXPECT_TRUE(source->calibration());
    EXPECT_EQ(monitor.opcodes.size(), 4u);
}

TEST_F(RealSenseSource, ABusyMonitorDelaysTheOpenUntilItsFeaturesAreComplete)
{
    monitor.busy_after_set = 1;
    create(Role::depth);
    auto const before = steady_clock::now();
    EXPECT_EQ(error_of(source->finish()), Errc::busy);
    EXPECT_GE(source->ready_at(), before + 60ms);
    EXPECT_EQ(finish(), 4);
    parse();
    EXPECT_TRUE(source->monitor_status());
    EXPECT_THAT(monitor.opcodes, ElementsAre(opcode::GVD, opcode::GETINTCAL, opcode::UAMG, opcode::GETINTCAL));
    EXPECT_EQ(map->get<String>("DeviceFirmwareVersion")->get(), "5.17.0.10");
    EXPECT_FLOAT_EQ(map->get<Float>("Scan3dBaseline")->get().value_or(0.0), 0.095f);
}

TEST_F(RealSenseSource, ABusyDepthUnitProbeIsResumed)
{
    xu.failure = std::make_error_code(std::errc::device_or_resource_busy);
    create(Role::depth);
    EXPECT_EQ(error_of(source->finish()), Errc::busy);
    EXPECT_TRUE(monitor.opcodes.empty());
    xu.failure = {};
    EXPECT_EQ(finish(), 1);
    parse();
    EXPECT_NE(map->get("EmitterMode"), nullptr);
    EXPECT_NE(map->get("DeviceFirmwareVersion"), nullptr);
}

TEST_F(RealSenseSource, ReadyAtFollowsTheLastValueSent)
{
    xu.busy_after_set = 1;
    open(Role::depth);
    auto const before = steady_clock::now();
    EXPECT_EQ(error_of(map->get<Enumeration>("EmitterMode")->set("Off")), Errc::busy);
    EXPECT_GE(source->ready_at(), before + 100ms);
}

TEST_F(RealSenseSource, TheNodeKnowsItsDriver)
{
    open(Role::depth, uvc::d455_depth(), uvc::v4l2::Driver::tegra);
    EXPECT_EQ(source->node().driver(), uvc::v4l2::Driver::tegra);
}

TEST_F(RealSenseSource, ADeviceControlNamedLikeARealSenseFeatureGivesWay)
{
    uvc::Model model = uvc::d455_depth();
    model.controls.push_back({"Device Temperature", uvc::Meaning::none, uvc::ControlType::integer, 0, 100, 1, {}, false, false});
    open(Role::depth, std::move(model));
    ASSERT_TRUE(map);
    EXPECT_EQ(map->get<Float>("DeviceTemperature")->get(), 23.0);
    EXPECT_NE(map->get<Integer>("DeviceTemperature2"), nullptr);
}
