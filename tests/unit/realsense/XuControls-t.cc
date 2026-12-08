#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include <linux/videodev2.h>

#include <optional>

#include "kickcam/genapi/NodeMap.h"
#include "realsense/Role.h"
#include "realsense/XuControls.h"
#include "uvc/v4l2/FakeDriver.h"
#include "uvc/v4l2/Node.h"
#include "uvc/helpers.h"
#include "FakeXu.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::genapi;
using namespace kickcam::realsense;
using testing::ElementsAre;

namespace
{
    std::vector<std::string> names_of(std::vector<uvc::Control> const& controls)
    {
        std::vector<std::string> names;
        for (uvc::Control const& control : controls)
        {
            names.push_back(control.name);
        }
        return names;
    }

    std::vector<std::string> features_of(Category const* category)
    {
        std::vector<std::string> names;
        for (Node const* feature : category->features())
        {
            names.push_back(feature->name());
        }
        return names;
    }

    std::vector<std::string> entries_of(Enumeration const* enumeration)
    {
        std::vector<std::string> names;
        for (EnumEntry const* entry : enumeration->entries())
        {
            names.push_back(entry->name());
        }
        return names;
    }

    std::vector<FakeXu::Request> sets_of(FakeXu const& device)
    {
        std::vector<FakeXu::Request> sets;
        for (FakeXu::Request const& sent : device.requests)
        {
            if (sent.request == request::SET_CUR)
            {
                sets.push_back(sent);
            }
        }
        return sets;
    }
}

class RealSenseXuControls : public testing::Test
{
protected:
    void SetUp() override
    {
        uvc::v4l2::fake_driver = &driver;
    }

    void TearDown() override
    {
        map.reset();
        node.reset();
        uvc::v4l2::fake_driver = nullptr;
    }

    // The fake exposes the D455 depth extension controls.
    testing::AssertionResult open()
    {
        uvc::Model model = uvc::d455_depth();
        std::size_t const own = model.controls.size();
        controls.emplace(xu);
        auto probed = controls->probe();
        if (not probed)
        {
            return testing::AssertionFailure() << probed.error().message();
        }
        node.emplace(driver.fd, model_of(std::move(model), Role::depth), std::vector<uint32_t>(own, V4L2_CID_GAIN));
        node->registers().add_controls(controls->controls(), "RealSenseControl", *controls);
        auto parsed = NodeMap::parse(node->registers().xml({"RealSenseControl"}), *node);
        if (not parsed)
        {
            return testing::AssertionFailure() << parsed.error().message();
        }
        map.emplace(std::move(*parsed));
        return testing::AssertionSuccess();
    }

    uvc::v4l2::FakeDriver driver;
    FakeXu device = d455();
    Xu xu{device.query()};
    std::optional<XuControls> controls;
    std::optional<uvc::v4l2::Node> node;
    std::optional<NodeMap> map;
};

TEST_F(RealSenseXuControls, D455DepthNodeGainsTheDepthUnitFeatures)
{
    ASSERT_TRUE(open());

    EXPECT_THAT(features_of(map->get<Category>("AcquisitionControl")),
                ElementsAre("AcquisitionMode", "AcquisitionStart", "AcquisitionStop", "AcquisitionFrameRate", "ExposureAuto", "ExposureTime"));
    EXPECT_THAT(features_of(map->get<Category>("RealSenseControl")),
                ElementsAre("ExposureAutoMode", "EmitterMode", "LaserPower", "EmitterFrequency", "ThermalCompensation"));

    auto exposure = map->get<Float>("ExposureTime");
    EXPECT_EQ(exposure->min(), 1.0);
    EXPECT_EQ(exposure->max(), 200000.0);
    EXPECT_EQ(exposure->get(), 33000.0);
    EXPECT_EQ(map->get<Enumeration>("ExposureAuto")->get(), "Continuous");
    EXPECT_THAT(entries_of(map->get<Enumeration>("ExposureAutoMode")), ElementsAre("Regular", "Accelerated"));
    EXPECT_THAT(entries_of(map->get<Enumeration>("EmitterMode")), ElementsAre("Off", "Laser", "LaserAuto"));
    EXPECT_EQ(map->get<Enumeration>("EmitterMode")->get(), "Laser");
    EXPECT_THAT(entries_of(map->get<Enumeration>("EmitterFrequency")), ElementsAre("Freq57kHz", "Freq91kHz"));
    EXPECT_EQ(map->get<Boolean>("ThermalCompensation")->get(), true);

    auto power = map->get<Integer>("LaserPower");
    EXPECT_EQ(power->min(), 0);
    EXPECT_EQ(power->max(), 360);
    EXPECT_EQ(power->inc(), 30);
    EXPECT_EQ(power->get(), 150);

    EXPECT_NE(map->get<Float>("Gain"), nullptr);
}

TEST_F(RealSenseXuControls, ValuesAreSentLittleEndianAtTheirSize)
{
    ASSERT_TRUE(open());
    ASSERT_TRUE(map->get<Enumeration>("ExposureAuto")->set("Off"));
    ASSERT_TRUE(map->get<Float>("ExposureTime")->set(100000.0));
    ASSERT_TRUE(map->get<Integer>("LaserPower")->set(300));
    ASSERT_TRUE(map->get<Enumeration>("EmitterFrequency")->set("Freq91kHz"));
    ASSERT_TRUE(map->get<Enumeration>("EmitterMode")->set("LaserAuto"));
    ASSERT_TRUE(map->get<Boolean>("ThermalCompensation")->set(false));
    ASSERT_TRUE(map->get<Enumeration>("ExposureAutoMode")->set("Accelerated"));
    EXPECT_THAT(sets_of(device), ElementsAre(FakeXu::Request{selector::AUTO_EXPOSURE, request::SET_CUR, {0}},
                                             FakeXu::Request{selector::EXPOSURE, request::SET_CUR, {0xA0, 0x86, 0x01, 0x00}},
                                             FakeXu::Request{selector::LASER_POWER, request::SET_CUR, {0x2C, 0x01}},
                                             FakeXu::Request{selector::EMITTER_FREQUENCY, request::SET_CUR, {1, 0}},
                                             FakeXu::Request{selector::EMITTER, request::SET_CUR, {2}},
                                             FakeXu::Request{selector::THERMAL_COMPENSATION, request::SET_CUR, {0}},
                                             FakeXu::Request{selector::AUTO_EXPOSURE_MODE, request::SET_CUR, {1}}));
    EXPECT_EQ(map->get<Float>("ExposureTime")->get(), 100000.0);
}

TEST_F(RealSenseXuControls, LaserPowerIsLockedWhileTheEmitterIsOffAndExposureWhileAuto)
{
    ASSERT_TRUE(open());
    EXPECT_EQ(error_of(map->get<Float>("ExposureTime")->set(10000.0)), Errc::locked);
    EXPECT_EQ(map->get<Integer>("LaserPower")->access(), Access::RW);

    ASSERT_TRUE(map->get<Enumeration>("EmitterMode")->set("Off"));
    EXPECT_EQ(map->get<Integer>("LaserPower")->access(), Access::RO);
    EXPECT_EQ(error_of(map->get<Integer>("LaserPower")->set(60)), Errc::locked);
    ASSERT_TRUE(map->get<Enumeration>("ExposureAuto")->set("Off"));
    EXPECT_EQ(map->get<Float>("ExposureTime")->access(), Access::RW);
}

TEST_F(RealSenseXuControls, ABusyDeviceAnswersAtOnceAndTheSameSetThenOnlyReadsBack)
{
    device.busy_after_set = 2;
    ASSERT_TRUE(open());
    Enumeration& mode = *map->get<Enumeration>("EmitterMode");
    auto const before = steady_clock::now();
    EXPECT_EQ(error_of(mode.set("Off")), Errc::busy);
    auto const after = steady_clock::now();
    EXPECT_GE(controls->ready_at(), before + 100ms);
    EXPECT_LE(controls->ready_at(), after + 100ms);
    EXPECT_EQ(error_of(mode.set("Off")), Errc::busy);
    EXPECT_TRUE(mode.set("Off"));
    EXPECT_THAT(sets_of(device), ElementsAre(FakeXu::Request{selector::EMITTER, request::SET_CUR, {0}}));
    EXPECT_EQ(map->get<Integer>("LaserPower")->access(), Access::RO);

    EXPECT_EQ(error_of(mode.set("Laser")), Errc::busy);
    EXPECT_EQ(error_of(mode.set("LaserAuto")), Errc::busy);
    EXPECT_THAT(sets_of(device), ElementsAre(FakeXu::Request{selector::EMITTER, request::SET_CUR, {0}},
                                             FakeXu::Request{selector::EMITTER, request::SET_CUR, {1}},
                                             FakeXu::Request{selector::EMITTER, request::SET_CUR, {2}}));

    device.busy = 1;
    EXPECT_EQ(error_of(mode.get()), Errc::busy);
    EXPECT_EQ(mode.get(), "LaserAuto");
}

TEST_F(RealSenseXuControls, ValueTheDeviceKeepsIsLocked)
{
    device.controls[selector::EMITTER_FREQUENCY].frozen = true;
    ASSERT_TRUE(open());
    EXPECT_EQ(error_of(map->get<Enumeration>("EmitterFrequency")->set("Freq91kHz")), Errc::locked);
    EXPECT_EQ(map->get<Enumeration>("EmitterFrequency")->get(), "Freq57kHz");
}

TEST_F(RealSenseXuControls, ValuesOffTheRangeNeverReachTheDevice)
{
    ASSERT_TRUE(open());
    std::size_t const power = 4;
    std::size_t const emitter = 3;
    EXPECT_EQ(error_of(controls->set_control(power, 390)), Errc::out_of_range);
    EXPECT_EQ(error_of(controls->set_control(power, 31)), Errc::out_of_range);
    EXPECT_EQ(error_of(controls->set_control(power, -30)), Errc::out_of_range);
    EXPECT_EQ(error_of(controls->set_control(emitter, 3)), Errc::out_of_range);
    EXPECT_TRUE(sets_of(device).empty());
}

TEST_F(RealSenseXuControls, ControlsTheDeviceDoesNotAnswerForAreLeftOut)
{
    device.controls.erase(selector::EMITTER_FREQUENCY);
    device.controls[selector::AUTO_EXPOSURE_MODE].info = 0x01;
    device.controls[selector::LASER_POWER].current = {150, 0, 0, 0};
    ASSERT_TRUE(open());
    EXPECT_THAT(names_of(controls->controls()), ElementsAre("Auto Exposure", "Exposure Time", "Emitter Mode", "Thermal Compensation"));
    EXPECT_EQ(map->get("LaserPower"), nullptr);
}

TEST_F(RealSenseXuControls, NodeWithoutTheDepthUnitGainsNothing)
{
    device.controls.clear();
    ASSERT_TRUE(open());
    EXPECT_TRUE(controls->controls().empty());
    EXPECT_EQ(map->get("RealSenseControl"), nullptr);
    EXPECT_EQ(map->get("ExposureTime"), nullptr);
}

class RealSenseColour : public uvc::UvcTest
{
};

TEST_F(RealSenseColour, GainIsLockedUnderAutoExposure)
{
    backend.values[uvc::d455_colour_control::GAIN] = 64;
    backend.values[uvc::d455_colour_control::AUTO_EXPOSURE] = uvc::exposure_mode::APERTURE_PRIORITY;
    ASSERT_TRUE(open(model_of(uvc::d455_colour(), Role::color), {uvc::YUYV, 640, 480, {1, 30}}));

    auto gain = map->get<Float>("Gain");
    EXPECT_EQ(gain->access(), Access::RO);
    EXPECT_EQ(error_of(gain->set(70.0)), Errc::locked);
    EXPECT_EQ(backend.values[uvc::d455_colour_control::GAIN], 64);

    ASSERT_TRUE(map->get<Enumeration>("ExposureAuto")->set("Off"));
    EXPECT_EQ(gain->access(), Access::RW);
    EXPECT_TRUE(gain->set(70.0));
    EXPECT_EQ(backend.values[uvc::d455_colour_control::GAIN], 70);
}

TEST_F(RealSenseXuControls, DepthGainIsNotLockedByAutoExposure)
{
    ASSERT_TRUE(open());
    EXPECT_FALSE(node->model().gain_locked_by_auto_exposure);
}

TEST(RealSenseModel, OnlyTheColourSourceLocksGain)
{
    for (Role role : {Role::depth, Role::infrared})
    {
        EXPECT_FALSE(model_of(uvc::d455_colour(), role).gain_locked_by_auto_exposure);
    }
    EXPECT_TRUE(model_of(uvc::d455_colour(), Role::color).gain_locked_by_auto_exposure);
}

TEST(RealSenseXuProbe, DeviceLossStopsTheProbe)
{
    FakeXu device = d455();
    device.failure = std::make_error_code(std::errc::no_such_device);
    Xu xu{device.query()};
    XuControls controls{xu};
    EXPECT_EQ(error_of(controls.probe()), Errc::device_lost);

    device.failure = std::make_error_code(std::errc::io_error);
    EXPECT_EQ(error_of(controls.probe()), std::errc::io_error);

    device.failure = std::make_error_code(std::errc::device_or_resource_busy);
    EXPECT_EQ(error_of(controls.probe()), Errc::busy);

    device.failure = {};
    EXPECT_TRUE(controls.probe());
    EXPECT_EQ(controls.controls().size(), 7u);
}

TEST(RealSenseXuProbe, MissingSelectorsAreNotFailures)
{
    FakeXu device = d455();
    device.controls.erase(selector::EMITTER_FREQUENCY);
    Xu xu{device.query()};
    XuControls controls{xu};
    EXPECT_TRUE(controls.probe());
    EXPECT_EQ(controls.controls().size(), 6u);
}
