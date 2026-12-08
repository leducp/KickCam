#include <gtest/gtest.h>

#include <memory>
#include <string>

#include "common/helpers.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/genapi/NodeMap.h"
#include "touptek/CameraDevice.h"
#include "touptek/Program.h"
#include "touptek/helpers.h"
#include "finish.h"

using namespace kickcam;
using namespace kickcam::genapi;
using namespace kickcam::touptek;

namespace
{
    class FakeAcquisition : public Acquisition
    {
    public:
        result<void> start() override
        {
            on = true;
            return {};
        }

        result<void> stop() override
        {
            on = false;
            return {};
        }

        result<void> trigger() override
        {
            ++triggers;
            return {};
        }

        bool acquiring() const override
        {
            return on;
        }

        bool on{false};
        int triggers{0};
    };

    class TouptekRegisters : public testing::Test
    {
    protected:
        void SetUp() override
        {
            auto owned = std::make_unique<FakeTouptek>();
            camera = owned.get();
            auto opened = tools::finish(open_device(std::move(owned), ALTAIR_178C3, "TP", "ALTAIR178C3"));
            ASSERT_TRUE(opened);
            device.reset(static_cast<CameraDevice*>(opened->release()));
            auto xml = device->xml();
            ASSERT_TRUE(xml);
            auto parsed = NodeMap::parse(*xml, *device);
            ASSERT_TRUE(parsed) << parsed.error().message();
            map = std::make_unique<NodeMap>(std::move(*parsed));
            camera->requests.clear();
        }

        template<typename T>
        T& node(std::string_view name)
        {
            T* found = map->get<T>(name);
            EXPECT_NE(found, nullptr) << name;
            return *found;
        }

        FakeTouptek* camera{nullptr};
        std::unique_ptr<CameraDevice> device;
        std::unique_ptr<NodeMap> map;
    };
}

TEST_F(TouptekRegisters, EveryFeatureReads)
{
    Reads const reads = read_all(*map);
    EXPECT_TRUE(reads.failed.empty()) << testing::PrintToString(reads.failed);
    EXPECT_EQ(node<String>("DeviceVendorName").get(), "TP");
    EXPECT_EQ(node<String>("DeviceModelName").get(), "ALTAIR178C3");
    EXPECT_EQ(node<String>("DeviceSerialNumber").get(), "AA220823131143178C3E2ABF50A30D9");
    EXPECT_EQ(node<String>("DeviceFirmwareVersion").get(), "1.5.0.20180706");
    EXPECT_EQ(node<String>("DeviceVersion").get(), "2.0");
    EXPECT_DOUBLE_EQ(node<Float>("DeviceTemperature").get().value(), 22.625);
    EXPECT_EQ(node<Integer>("Width").get(), 3040);
    EXPECT_EQ(node<Integer>("Height").get(), 2048);
    EXPECT_EQ(node<Enumeration>("PixelFormat").get(), "BayerRG8");
    EXPECT_EQ(node<Integer>("PayloadSize").get(), 6'225'920);
    EXPECT_NEAR(node<Float>("AcquisitionFrameRate").get().value(), 59.85, 0.01);
    EXPECT_EQ(node<Enumeration>("TriggerSource").get(), "Software");
}

TEST(TouptekOpening, TheIdentityIsReadOnlyAfterTheWakePause)
{
    Wire expected;
    expected.key().run_state(1).run_state(0).run_state(1);
    auto owned = std::make_unique<FakeTouptek>();
    FakeTouptek* camera = owned.get();
    auto const before = steady_clock::now();
    auto opening = open_device(std::move(owned), ALTAIR_178C3, "TP", "ALTAIR178C3");
    ASSERT_TRUE(opening);
    EXPECT_EQ(camera->requests, expected.requests);
    EXPECT_GE((*opening)->ready_at(), before + WAKE_PAUSE);

    steady_clock::time_point const ready_at = (*opening)->ready_at();
    auto opened = (*opening)->step();
    if (opened)
    {
        EXPECT_GE(steady_clock::now(), ready_at);
    }
    else
    {
        EXPECT_EQ(error_of(opened), Errc::again);
        EXPECT_EQ(camera->requests, expected.requests);
        opened = tools::finish(std::move(opening));
    }
    ASSERT_TRUE(opened);
    expected.read(0xffff).text(0x1E).text(0x1F).eeprom(0, 4).eeprom(4096, 7341 + 32 - 4096);
    EXPECT_EQ(camera->requests, expected.requests);
}

TEST_F(TouptekRegisters, TheWindowKeepsToTheCameraGrid)
{
    EXPECT_EQ(error_of(node<Integer>("Width").set(3000)), Errc::out_of_range);
    ASSERT_TRUE(node<Integer>("Width").set(80));
    ASSERT_TRUE(node<Integer>("Height").set(3));
    EXPECT_EQ(error_of(node<Integer>("Height").set(1)), Errc::out_of_range);
    ASSERT_TRUE(node<Integer>("OffsetX").set(2960));
    EXPECT_EQ(error_of(node<Integer>("OffsetX").set(2962)), Errc::out_of_range);
    EXPECT_EQ(error_of(node<Integer>("OffsetX").set(2964)), Errc::out_of_range);
    ASSERT_TRUE(node<Integer>("OffsetY").set(2044));
    EXPECT_EQ(error_of(node<Integer>("OffsetY").set(801)), Errc::out_of_range);
    EXPECT_EQ(error_of(node<Integer>("Width").set(160)), Errc::out_of_range);
    EXPECT_EQ(node<Integer>("Width").max(), 80);
    EXPECT_EQ(node<Integer>("Width").inc(), 80);
    EXPECT_EQ(node<Integer>("OffsetX").inc(), 4);
    EXPECT_EQ(node<Integer>("PayloadSize").get(), 240);
}

TEST_F(TouptekRegisters, BinningHalvesTheWindowAndCoarsensOffsetX)
{
    ASSERT_TRUE(node<Integer>("Width").set(2000));
    ASSERT_TRUE(node<Integer>("OffsetX").set(1000));
    ASSERT_TRUE(node<Integer>("BinningHorizontal").set(2));
    EXPECT_EQ(node<Integer>("BinningVertical").get(), 2);
    EXPECT_EQ(node<Integer>("WidthMax").get(), 1520);
    EXPECT_EQ(node<Integer>("HeightMax").get(), 1024);
    EXPECT_EQ(node<Integer>("Width").get(), 1520);
    EXPECT_EQ(node<Integer>("Height").get(), 1024);
    EXPECT_EQ(node<Integer>("OffsetX").get(), 0);
    EXPECT_EQ(node<Integer>("OffsetX").inc(), 80);
    ASSERT_TRUE(node<Integer>("Width").set(400));
    EXPECT_EQ(error_of(node<Integer>("OffsetX").set(40)), Errc::out_of_range);
    ASSERT_TRUE(node<Integer>("OffsetX").set(240));
    EXPECT_NEAR(node<Float>("AcquisitionFrameRate").get().value(), 58.44, 0.01);
    EXPECT_EQ(error_of(node<Integer>("BinningHorizontal").set(3)), Errc::out_of_range);
}

TEST_F(TouptekRegisters, AcquisitionLocksAllButTheLiveSettings)
{
    EXPECT_EQ(error_of(node<Command>("AcquisitionStart").execute()), Errc::not_available);
    FakeAcquisition acquisition;
    device->registers().attach(&acquisition);
    ASSERT_TRUE(node<Command>("AcquisitionStart").execute());
    EXPECT_TRUE(acquisition.on);
    EXPECT_EQ(error_of(node<Integer>("Width").set(80)), Errc::locked);
    EXPECT_EQ(error_of(node<Enumeration>("PixelFormat").set("BayerRG16")), Errc::locked);
    EXPECT_EQ(error_of(node<Enumeration>("TriggerMode").set("On")), Errc::locked);
    EXPECT_TRUE(camera->requests.empty());

    ASSERT_TRUE(node<Float>("ExposureTime").set(20'000));
    ASSERT_TRUE(node<Float>("Gain").set(6));
    ASSERT_TRUE(node<Float>("BlackLevel").set(1280));
    Wire expected;
    expected.sensor(0x3007, 1).sensor(0x3034, 8).sensor(0x3035, 0).sensor(0x3036, 0).sensor(0x3007, 0).controller(0x4000, 0).controller(0x5000, 2531)
    .sensor(0x3007, 1).sensor16(0x301f, 60).sensor(0x3007, 0)
    .sensor(0x3007, 1).sensor16(0x3015, 80).sensor(0x3007, 0);
    EXPECT_EQ(camera->requests, expected.requests);
    EXPECT_NEAR(node<Float>("AcquisitionFrameRate").get().value(), 27e6 / (2531.0 * 214), 1e-6);

    ASSERT_TRUE(node<Command>("AcquisitionStop").execute());
    EXPECT_FALSE(acquisition.on);
    camera->requests.clear();
    ASSERT_TRUE(node<Float>("Gain").set(34));
    EXPECT_TRUE(camera->requests.empty());
    EXPECT_EQ(error_of(node<Float>("Gain").set(34.1)), Errc::out_of_range);
    EXPECT_EQ(error_of(node<Float>("ExposureTime").set(243)), Errc::out_of_range);
    device->registers().attach(nullptr);
}

TEST_F(TouptekRegisters, ALiveWriteThatFailsKeepsTheSetting)
{
    FakeAcquisition acquisition;
    device->registers().attach(&acquisition);
    ASSERT_TRUE(node<Command>("AcquisitionStart").execute());
    camera->fails = [](UsbRequest const&) { return true; };
    EXPECT_EQ(error_of(node<Float>("Gain").set(10)), Errc::device_error);
    EXPECT_DOUBLE_EQ(node<Float>("Gain").get().value(), 0.0);
    device->registers().attach(nullptr);
}

TEST_F(TouptekRegisters, SoftwareTriggerNeedsTriggerModeAndAnAcquisition)
{
    FakeAcquisition acquisition;
    device->registers().attach(&acquisition);
    EXPECT_EQ(error_of(node<Command>("TriggerSoftware").execute()), Errc::not_available);
    ASSERT_TRUE(node<Enumeration>("TriggerMode").set("On"));
    EXPECT_EQ(error_of(node<Command>("TriggerSoftware").execute()), Errc::not_available);
    ASSERT_TRUE(node<Command>("AcquisitionStart").execute());
    ASSERT_TRUE(node<Command>("TriggerSoftware").execute());
    EXPECT_EQ(acquisition.triggers, 1);
    device->registers().attach(nullptr);
}
