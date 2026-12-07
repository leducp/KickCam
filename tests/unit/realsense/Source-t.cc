#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include <fcntl.h>
#include <linux/videodev2.h>
#include <unistd.h>

#include <optional>

#include "kickcam/genapi/NodeMap.h"
#include "realsense/Source.h"
#include "uvc/Registers.h"
#include "uvc/helpers.h"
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
    };

    std::array<uint8_t, 4> const START{1, 0, 0, 0};
}

// The production routing over a node whose descriptor is /dev/null: what needs no V4L2 call works.
class RealSenseSource : public testing::Test
{
protected:
    void open(Role role)
    {
        uvc::Model model = uvc::d455_depth();
        std::vector<uint32_t> ids(model.controls.size(), V4L2_CID_GAIN);
        source.emplace(uvc::v4l2::Queried{::open("/dev/null", O_RDWR | O_CLOEXEC), std::move(model), std::move(ids)}, xu.query(),
                       monitor.query(), ::dup(lock.fd()), role);
        auto xml = source->xml();
        ASSERT_TRUE(xml);
        auto parsed = NodeMap::parse(*xml, *source);
        ASSERT_TRUE(parsed) << parsed.error();
        map.emplace(std::move(*parsed));
    }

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
