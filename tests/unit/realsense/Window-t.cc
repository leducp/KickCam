#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include <optional>

#include "kickcam/genapi/NodeMap.h"
#include "realsense/Window.h"
#include "uvc/Description.h"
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
    // uvc's registers below address::EXTENSION, the window's from there, as the realsense device routes them.
    class SourcePort : public Port
    {
    public:
        SourcePort(Port& node, Window& window)
            : node_{node}
            , window_{window}
        {
        }

        result<void> read(uint64_t address, std::span<uint8_t> data) override
        {
            if (address >= uvc::address::EXTENSION)
            {
                return window_.read(address, data);
            }
            return node_.read(address, data);
        }

        result<void> write(uint64_t address, std::span<uint8_t const> data) override
        {
            if (address >= uvc::address::EXTENSION)
            {
                return window_.write(address, data);
            }
            return node_.write(address, data);
        }

    private:
        Port& node_;
        Window& window_;
    };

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
        return Facts{"5.17.0.10", 1.0f, 95.0f, {{848, 480, 430.0f, 430.0f, 424.5f, 240.25f, {}}, {1280, 720, 650.0f, 650.0f, 640.0f, 360.0f, {}}}};
    }
}

class RealSenseWindow : public testing::Test
{
protected:
    testing::AssertionResult open(Facts facts)
    {
        uvc::Model model = uvc::d455_depth();
        backend.current = {uvc::Z16, 848, 480, {1, 30}};
        backend.values[0] = 16;
        std::size_t const controls = model.controls.size();
        registers.emplace(std::move(model), backend);
        window.emplace(xu, *registers, std::move(facts));
        port.emplace(*registers, *window);
        auto parsed = NodeMap::parse(uvc::describe(registers->model(), window->extension(controls)), *port);
        if (not parsed)
        {
            return testing::AssertionFailure() << parsed.error();
        }
        map.emplace(std::move(*parsed));
        return testing::AssertionSuccess();
    }

    FakeXu device = d455();
    Xu xu{device.query()};
    uvc::FakeBackend backend;
    std::optional<uvc::Registers> registers;
    std::optional<Window> window;
    std::optional<SourcePort> port;
    std::optional<NodeMap> map;
};

TEST_F(RealSenseWindow, DepthSourceHasScan3dFeaturesForItsMode)
{
    ASSERT_TRUE(open(depth_facts()));
    Reads const reads = read_all(*map);
    EXPECT_TRUE(reads.failed.empty()) << testing::PrintToString(reads.failed);
    EXPECT_THAT(features_of(map->get<Category>("Scan3dControl")),
                ElementsAre("Scan3dDistanceUnit", "Scan3dOutputMode", "Scan3dCoordinateSelector", "Scan3dCoordinateScale", "Scan3dInvalidDataFlag",
                            "Scan3dInvalidDataValue", "Scan3dFocalLength", "Scan3dPrincipalPointU", "Scan3dPrincipalPointV", "Scan3dBaseline"));
    EXPECT_EQ(map->get<Enumeration>("Scan3dDistanceUnit")->get(), "Millimeter");
    EXPECT_EQ(map->get<Enumeration>("Scan3dOutputMode")->get(), "RectifiedC");
    EXPECT_EQ(map->get<Float>("Scan3dCoordinateScale")->get(), 1.0);
    EXPECT_EQ(map->get<Boolean>("Scan3dInvalidDataFlag")->get(), true);
    EXPECT_EQ(map->get<Float>("Scan3dInvalidDataValue")->get(), 0.0);
    EXPECT_EQ(map->get<Float>("Scan3dBaseline")->get(), 95.0);
    EXPECT_EQ(map->get<Float>("Scan3dFocalLength")->get(), 430.0);
    EXPECT_EQ(map->get<Float>("Scan3dPrincipalPointU")->get(), 424.5);
    EXPECT_EQ(map->get<Float>("Scan3dPrincipalPointV")->get(), 240.25);
    EXPECT_EQ(error_of(map->get<Float>("Scan3dBaseline")->set(1.0)), Errc::not_writable);

    backend.current = {uvc::Z16, 1280, 720, {1, 30}};
    EXPECT_EQ(map->get<Float>("Scan3dFocalLength")->get(), 650.0);
    backend.current = {uvc::Z16, 640, 480, {1, 30}};
    EXPECT_EQ(error_of(map->get<Float>("Scan3dFocalLength")->get()), Errc::not_available);
}

TEST_F(RealSenseWindow, CalibrationReadAgainReplacesTheValues)
{
    ASSERT_TRUE(open(depth_facts()));
    window->update(Facts{"5.17.0.10", 0.1f, 94.0f, {{848, 480, 431.0f, 431.0f, 424.0f, 240.0f, {}}}});
    EXPECT_EQ(map->get<Float>("Scan3dFocalLength")->get(), 431.0);
    EXPECT_EQ(map->get<Float>("Scan3dBaseline")->get(), 94.0);
    EXPECT_NEAR(map->get<Float>("Scan3dCoordinateScale")->get().value_or(0.0), 0.1, 1e-7);
}

TEST_F(RealSenseWindow, FirmwareAndTemperaturesInDeviceControl)
{
    ASSERT_TRUE(open(depth_facts()));
    EXPECT_THAT(features_of(map->get<Category>("DeviceControl")),
                ElementsAre("DeviceVendorName", "DeviceModelName", "DeviceVersion", "DeviceSerialNumber", "DeviceUserID", "DeviceFirmwareVersion",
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

TEST_F(RealSenseWindow, OtherSourcesHaveNoScan3d)
{
    device.controls.clear();
    ASSERT_TRUE(open(Facts{"5.17.0.10", 0.0f, 0.0f, {}}));
    EXPECT_EQ(map->get("Scan3dControl"), nullptr);
    EXPECT_EQ(map->get("DeviceTemperature"), nullptr);
    EXPECT_EQ(map->get<String>("DeviceFirmwareVersion")->get(), "5.17.0.10");
    std::array<uint8_t, 8> value{};
    EXPECT_EQ(error_of(port->read(window::FOCAL_LENGTH, value)), Errc::invalid_address);
    EXPECT_EQ(error_of(port->read(window::TEMPERATURE, value)), Errc::invalid_address);
}

TEST_F(RealSenseWindow, WithoutTheHardwareMonitorNoFirmware)
{
    ASSERT_TRUE(open(Facts{"", 0.0f, 0.0f, {}}));
    EXPECT_EQ(map->get("DeviceFirmwareVersion"), nullptr);
    EXPECT_NE(map->get("DeviceTemperature"), nullptr);
}
