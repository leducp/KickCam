#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include <optional>

#include "kickcam/genapi/NodeMap.h"
#include "realsense/Features.h"
#include "uvc/Registers.h"
#include "uvc/helpers.h"
#include "FakeXu.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::genapi;
using namespace kickcam::realsense;
using testing::ElementsAre;

namespace
{
    std::vector<std::string> features_of(Category const* category)
    {
        std::vector<std::string> names;
        for (Node const* feature : category->features())
        {
            names.push_back(feature->name());
        }
        return names;
    }

    Facts depth_facts()
    {
        return Facts{"5.17.0.10", 1.0f, 0.095f, {{848, 480, 430.0f, 432.0f, 424.5f, 240.25f, {}}, {1280, 720, 650.0f, 650.0f, 640.0f, 360.0f, {}}}};
    }
}

class RealSenseFeatures : public testing::Test
{
protected:
    testing::AssertionResult open(Facts facts)
    {
        backend.current = {uvc::Z16, 848, 480, {1, 30}};
        backend.values[0] = 16;
        registers.emplace(uvc::d455_depth(), backend);
        features.emplace(xu, *registers, std::move(facts));
        auto parsed = NodeMap::parse(registers->xml({"Scan3dControl"}), *registers);
        if (not parsed)
        {
            return testing::AssertionFailure() << parsed.error().message();
        }
        map.emplace(std::move(*parsed));
        return testing::AssertionSuccess();
    }

    FakeXu device = d455();
    Xu xu{device.query()};
    uvc::FakeBackend backend;
    std::optional<uvc::Registers> registers;
    std::optional<Features> features;
    std::optional<NodeMap> map;
};

TEST_F(RealSenseFeatures, DepthSourceHasScan3dFeaturesForItsMode)
{
    ASSERT_TRUE(open(depth_facts()));
    Reads const reads = read_all(*map);
    EXPECT_TRUE(reads.failed.empty()) << testing::PrintToString(reads.failed);
    EXPECT_THAT(features_of(map->get<Category>("Scan3dControl")),
                ElementsAre("Scan3dDistanceUnit", "Scan3dOutputMode", "Scan3dCoordinateSelector", "Scan3dCoordinateScale", "Scan3dCoordinateOffset",
                            "Scan3dInvalidDataFlag", "Scan3dInvalidDataValue", "Scan3dFocalLength", "Scan3dAspectRatio", "Scan3dPrincipalPointU",
                            "Scan3dPrincipalPointV", "Scan3dBaseline"));
    EXPECT_EQ(map->get<Enumeration>("DeviceScanType")->get(), "Areascan3D");
    EXPECT_EQ(map->get<Enumeration>("Scan3dDistanceUnit")->get(), "Millimeter");
    EXPECT_EQ(map->get<Enumeration>("Scan3dOutputMode")->get(), "ProjectedC");
    EXPECT_EQ(map->get<Float>("Scan3dCoordinateScale")->get(), 1.0);
    EXPECT_EQ(map->get<Float>("Scan3dCoordinateScale")->unit(), "");
    EXPECT_EQ(map->get<Float>("Scan3dCoordinateOffset")->get(), 0.0);
    EXPECT_EQ(map->get<Boolean>("Scan3dInvalidDataFlag")->get(), true);
    EXPECT_EQ(map->get<Float>("Scan3dInvalidDataValue")->get(), 0.0);
    EXPECT_FLOAT_EQ(map->get<Float>("Scan3dBaseline")->get().value_or(0.0), 0.095f);
    EXPECT_EQ(map->get<Float>("Scan3dBaseline")->unit(), "m");
    EXPECT_EQ(map->get<Float>("Scan3dFocalLength")->get(), 430.0);
    EXPECT_EQ(map->get<Float>("Scan3dFocalLength")->unit(), "Pixel");
    EXPECT_DOUBLE_EQ(map->get<Float>("Scan3dAspectRatio")->get().value_or(0.0), 432.0 / 430.0);
    EXPECT_EQ(map->get<Float>("Scan3dPrincipalPointU")->get(), 424.5);
    EXPECT_EQ(map->get<Float>("Scan3dPrincipalPointV")->get(), 240.25);
    EXPECT_EQ(error_of(map->get<Float>("Scan3dBaseline")->set(1.0)), Errc::not_writable);

    backend.current = {uvc::Z16, 1280, 720, {1, 30}};
    EXPECT_EQ(map->get<Float>("Scan3dFocalLength")->get(), 650.0);
    backend.current = {uvc::Z16, 640, 480, {1, 30}};
    EXPECT_EQ(error_of(map->get<Float>("Scan3dFocalLength")->get()), Errc::not_available);
}

TEST_F(RealSenseFeatures, CalibrationReadAgainReplacesTheValues)
{
    ASSERT_TRUE(open(depth_facts()));
    features->update(Facts{"5.17.0.10", 0.1f, 0.094f, {{848, 480, 431.0f, 431.0f, 424.0f, 240.0f, {}}}});
    EXPECT_EQ(map->get<Float>("Scan3dFocalLength")->get(), 431.0);
    EXPECT_FLOAT_EQ(map->get<Float>("Scan3dBaseline")->get().value_or(0.0), 0.094f);
    EXPECT_NEAR(map->get<Float>("Scan3dCoordinateScale")->get().value_or(0.0), 0.1, 1e-7);
}

TEST_F(RealSenseFeatures, FirmwareAndTemperaturesInDeviceControl)
{
    ASSERT_TRUE(open(depth_facts()));
    EXPECT_THAT(features_of(map->get<Category>("DeviceControl")),
                ElementsAre("DeviceSFNCVersionMajor", "DeviceSFNCVersionMinor", "DeviceSFNCVersionSubMinor", "DeviceTLType", "DeviceScanType",
                            "DeviceVendorName", "DeviceModelName", "DeviceVersion", "DeviceSerialNumber", "DeviceFirmwareVersion",
                            "DeviceTemperatureSelector", "DeviceTemperature"));
    EXPECT_EQ(map->get<String>("DeviceFirmwareVersion")->get(), "5.17.0.10");

    auto selector = map->get<Enumeration>("DeviceTemperatureSelector");
    auto temperature = map->get<Float>("DeviceTemperature");
    EXPECT_EQ(selector->get(), "Mainboard");
    EXPECT_EQ(temperature->get(), 23.0);
    ASSERT_TRUE(selector->set("Projector"));
    EXPECT_EQ(temperature->get(), 21.0);

    device.controls[selector::TEMPERATURES].current = {0, 1, 21, 0xFE};
    EXPECT_EQ(error_of(temperature->get()), Errc::not_available);
    ASSERT_TRUE(selector->set("Mainboard"));
    EXPECT_EQ(temperature->get(), -2.0);
}

TEST_F(RealSenseFeatures, OtherSourcesHaveNoScan3d)
{
    device.controls.clear();
    ASSERT_TRUE(open(Facts{"5.17.0.10", 0.0f, 0.0f, {}}));
    EXPECT_EQ(map->get("Scan3dControl"), nullptr);
    EXPECT_EQ(map->get<Enumeration>("DeviceScanType")->get(), "Areascan");
    EXPECT_EQ(map->get("DeviceTemperature"), nullptr);
    EXPECT_EQ(map->get<String>("DeviceFirmwareVersion")->get(), "5.17.0.10");
    EXPECT_FALSE(registers->contains("Scan3dFocalLength"));
}

TEST_F(RealSenseFeatures, WithoutTheHardwareMonitorNoFirmware)
{
    ASSERT_TRUE(open(Facts{"", 0.0f, 0.0f, {}}));
    EXPECT_EQ(map->get("DeviceFirmwareVersion"), nullptr);
    EXPECT_NE(map->get("DeviceTemperature"), nullptr);
}
