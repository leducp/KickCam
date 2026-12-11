#include <gtest/gtest.h>

#include <array>
#include <bit>
#include <memory>
#include <string>

#include "common/UsbCameraFixture.h"
#include "common/helpers.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/bytes.h"
#include "kickcam/genapi/NodeMap.h"
#include "playerone/CameraDevice.h"
#include "playerone/helpers.h"

using namespace kickcam;
using namespace kickcam::genapi;
using namespace kickcam::playerone;

namespace
{
    class FakeAcquisition : public VirtualRegisters::Acquisition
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

        bool acquiring() const override
        {
            return on;
        }

        bool on{false};
    };

    class PlayerOneRegisters : public UsbCameraFixture<FakePlayerOne, CameraDevice>
    {
    protected:
        void SetUp() override
        {
            open_camera(SATURN_C_SQR, "Player One", "Saturn-C SQR");
            camera->requests.clear();
        }
    };
}

TEST_F(PlayerOneRegisters, EveryFeatureReads)
{
    Reads const reads = read_all(*map);
    EXPECT_TRUE(reads.failed.empty()) << testing::PrintToString(reads.failed);
    EXPECT_EQ(node<String>("DeviceVendorName").get(), "Player One");
    EXPECT_EQ(node<String>("DeviceModelName").get(), "Saturn-C SQR");
    EXPECT_EQ(node<String>("DeviceSerialNumber").get(), "CAMTEST0000000000042");
    EXPECT_EQ(node<String>("DeviceFirmwareVersion").get(), "12/0c.01.15.02.00");
    EXPECT_DOUBLE_EQ(node<Float>("DeviceTemperature").get().value(), 26.1);
    EXPECT_EQ(node<Integer>("Width").get(), 3008);
    EXPECT_EQ(node<Integer>("PayloadSize").get(), 3008 * 3008);
    EXPECT_EQ(node<Enumeration>("PixelFormat").get(), "BayerRG8");
    EXPECT_DOUBLE_EQ(node<Float>("ExposureTime").get().value(), 10'000.0);
    EXPECT_EQ(node<Integer>("DeviceLinkThroughputLimit").get(), 90 * 4'106'000);
    EXPECT_DOUBLE_EQ(node<Float>("BalanceRatio").get().value(), 1.0);
    EXPECT_DOUBLE_EQ(node<Float>("BlackLevel").get().value(), 35.0);
}

TEST_F(PlayerOneRegisters, GeometryKeepsInsideTheSensor)
{
    Integer& width = node<Integer>("Width");
    Integer& offset_x = node<Integer>("OffsetX");
    EXPECT_TRUE(width.set(1000));
    EXPECT_EQ(offset_x.max(), (3008 - 1000) / 16 * 16);
    EXPECT_EQ(offset_x.inc(), 16);
    EXPECT_TRUE(offset_x.set(512));
    EXPECT_EQ(width.max(), 3008 - 512);
    EXPECT_EQ(error_of(width.set(3000)), Errc::out_of_range);
    EXPECT_EQ(error_of(width.set(1002)), Errc::out_of_range);
    EXPECT_EQ(error_of(offset_x.set(520)), Errc::out_of_range);
    EXPECT_EQ(error_of(node<Integer>("Height").set(32)), Errc::out_of_range);

    EXPECT_TRUE(node<Integer>("BinningHorizontal").set(3));
    EXPECT_EQ(node<Integer>("BinningVertical").get(), 3);
    EXPECT_EQ(node<Integer>("WidthMax").get(), 1000);
    EXPECT_EQ(node<Integer>("HeightMax").get(), 1002);
    EXPECT_EQ(width.get(), 1000);
    EXPECT_EQ(offset_x.get(), 0);
    EXPECT_EQ(node<Integer>("Height").get(), 1002);

    EXPECT_TRUE(node<Enumeration>("PixelFormat").set("BayerRG16"));
    EXPECT_EQ(node<Integer>("PayloadSize").get(), 1000 * 1002 * 2);
    EXPECT_TRUE(camera->requests.empty());
}

TEST_F(PlayerOneRegisters, UnitsConvert)
{
    EXPECT_TRUE(node<Float>("Gain").set(12.5));
    EXPECT_EQ(device->registers().settings().gain, 125u);
    EXPECT_EQ(error_of(node<Float>("Gain").set(60.1)), Errc::out_of_range);

    EXPECT_TRUE(node<Enumeration>("BalanceRatioSelector").set("Blue"));
    EXPECT_TRUE(node<Float>("BalanceRatio").set(2.0));
    EXPECT_EQ(device->registers().settings().balance[2], 0x8000);
    EXPECT_EQ(device->registers().settings().balance[0], 0x4000);

    EXPECT_TRUE(node<Integer>("DeviceLinkThroughputLimit").set(100 * 4'106'000));
    EXPECT_EQ(device->registers().settings().throughput, 100u);
    EXPECT_EQ(error_of(node<Float>("ExposureTime").set(5.0)), Errc::out_of_range);
    EXPECT_TRUE(node<Enumeration>("SensorMode").set("LowNoise"));
    EXPECT_EQ(device->registers().settings().mode, SensorMode::low_noise);
    EXPECT_TRUE(camera->requests.empty());
}

TEST_F(PlayerOneRegisters, AcquisitionLocksAllButTheLiveSettings)
{
    EXPECT_EQ(error_of(node<Command>("AcquisitionStart").execute()), Errc::not_available);

    FakeAcquisition acquisition;
    device->registers().attach(&acquisition);
    EXPECT_TRUE(node<Command>("AcquisitionStart").execute());
    EXPECT_TRUE(acquisition.on);
    EXPECT_EQ(node<Integer>("TLParamsLocked").get(), 1);
    EXPECT_EQ(error_of(node<Integer>("Width").set(1000)), Errc::locked);

    EXPECT_TRUE(node<Float>("Gain").set(30.0));
    Wire gain;
    gain.sensor(0x02d, 0x01).attenuator(0x00).sensor(0x04d, 0x0a).sensor(0x1c4, 0x12).sensor(0x1c5, 0x12).sensor(0x1c6, 0x12)
    .sensor_burst(0x030, {0xdc, 0x0d});
    EXPECT_EQ(camera->requests, gain.requests);

    camera->requests.clear();
    EXPECT_TRUE(node<Float>("BlackLevel").set(100.0));
    Wire black;
    black.sensor_burst(0x040, {25, 0, 25, 0});
    EXPECT_EQ(camera->requests, black.requests);

    EXPECT_TRUE(node<Command>("AcquisitionStop").execute());
    EXPECT_FALSE(acquisition.on);
    EXPECT_TRUE(node<Integer>("Width").set(1000));
    device->registers().attach(nullptr);
}

TEST_F(PlayerOneRegisters, ShortExposuresGoOutWhileAcquiring)
{
    ASSERT_TRUE(node<Enumeration>("PixelFormat").set("BayerRG16"));
    Float& exposure = node<Float>("ExposureTime");
    EXPECT_EQ(exposure.max(), 3'600'000'000.0);
    FakeAcquisition acquisition;
    device->registers().attach(&acquisition);
    ASSERT_TRUE(node<Command>("AcquisitionStart").execute());
    EXPECT_EQ(exposure.access(), Access::RW);
    EXPECT_EQ(exposure.max(), 1'999'999.0);

    EXPECT_TRUE(exposure.set(1'500'000.0));
    Wire block;
    block.sensor_burst(0x016, {0x02, 0x00}).controller_burst(0x28, {0x23, 0x00})
    .controller_burst(0x14, {0x51, 0x01, 0xbe, 0x5b, 0x01}).controller(0x03, 0x00)
    .controller_burst(0x20, {0x87, 0x93, 0x03, 0x00});
    EXPECT_EQ(camera->requests, block.requests);

    camera->requests.clear();
    EXPECT_EQ(error_of(exposure.set(2'000'000.0)), Errc::out_of_range);
    std::array<uint8_t, 8> raw{};
    store<std::endian::little>(raw.data(), std::bit_cast<uint64_t>(2'000'000.0));
    auto refused = device->registers().write(device->registers().address("ExposureTime"), raw);
    EXPECT_EQ(error_of(refused), Errc::out_of_range);
    EXPECT_NE(refused.error().detail.find("while acquiring"), std::string::npos);
    EXPECT_TRUE(camera->requests.empty());
    EXPECT_EQ(device->registers().settings().exposure, 1'500'000.0);

    EXPECT_TRUE(node<Command>("AcquisitionStop").execute());
    EXPECT_EQ(exposure.max(), 3'600'000'000.0);
    EXPECT_TRUE(exposure.set(2'000'000.0));
    device->registers().attach(nullptr);
}

TEST_F(PlayerOneRegisters, ALongExposureLocksExposureTimeWhileAcquiring)
{
    Float& exposure = node<Float>("ExposureTime");
    ASSERT_TRUE(exposure.set(2'000'000.0));
    FakeAcquisition acquisition;
    device->registers().attach(&acquisition);
    ASSERT_TRUE(node<Command>("AcquisitionStart").execute());
    EXPECT_EQ(exposure.access(), Access::RO);
    EXPECT_EQ(error_of(exposure.set(10'000.0)), Errc::locked);
    EXPECT_TRUE(camera->requests.empty());

    EXPECT_TRUE(node<Command>("AcquisitionStop").execute());
    EXPECT_TRUE(exposure.set(10'000.0));
    device->registers().attach(nullptr);
}

TEST_F(PlayerOneRegisters, FrameRateIsWritableOnlyWhenEnabled)
{
    Float& rate = node<Float>("AcquisitionFrameRate");
    Float& resulting = node<Float>("AcquisitionResultingFrameRate");
    EXPECT_EQ(rate.access(), Access::RO);
    EXPECT_EQ(rate.get(), 10.0);
    EXPECT_EQ(resulting.get(), frame_rate(SATURN_C_SQR, device->registers().settings()));
    EXPECT_GT(resulting.get().value_or(0.0), 40.0);
    EXPECT_EQ(error_of(rate.set(20.0)), Errc::locked);
    EXPECT_TRUE(node<Boolean>("AcquisitionFrameRateEnable").set(true));
    EXPECT_TRUE(rate.set(20.0));
    EXPECT_EQ(device->registers().settings().rate, 20.0);
    EXPECT_EQ(rate.get(), 20.0);
    EXPECT_EQ(resulting.get(), 20.0);

    EXPECT_TRUE(node<Integer>("TLParamsLocked").set(1));
    EXPECT_EQ(error_of(rate.set(30.0)), Errc::locked);
    EXPECT_EQ(error_of(node<Integer>("Width").set(1000)), Errc::locked);
    EXPECT_TRUE(node<Integer>("TLParamsLocked").set(0));
    EXPECT_TRUE(rate.set(30.0));
}

TEST_F(PlayerOneRegisters, SingleEntrySelectorsAndModes)
{
    EXPECT_EQ(node<Enumeration>("DeviceTemperatureSelector").get(), "Sensor");
    EXPECT_EQ(node<Enumeration>("DeviceTemperatureSelector").access(), Access::RO);
    EXPECT_EQ(node<Enumeration>("DeviceLinkThroughputLimitMode").get(), "On");
    EXPECT_EQ(node<Enumeration>("DeviceScanType").get(), "Areascan");
}

TEST_F(PlayerOneRegisters, RefusedLiveSettingsKeepTheirValues)
{
    FakeAcquisition acquisition;
    device->registers().attach(&acquisition);
    ASSERT_TRUE(node<Command>("AcquisitionStart").execute());
    double const gain = node<Float>("Gain").get().value();
    double const black_level = node<Float>("BlackLevel").get().value();
    double const ratio = node<Float>("BalanceRatio").get().value();
    double const exposure = node<Float>("ExposureTime").get().value();

    camera->fails = [](UsbRequest const&) { return true; };
    EXPECT_EQ(error_of(node<Float>("Gain").set(gain + 10.0)), Errc::device_error);
    EXPECT_EQ(error_of(node<Float>("BlackLevel").set(black_level + 10.0)), Errc::device_error);
    EXPECT_EQ(error_of(node<Float>("BalanceRatio").set(ratio + 0.5)), Errc::device_error);
    EXPECT_EQ(error_of(node<Float>("ExposureTime").set(exposure * 2.0)), Errc::device_error);
    camera->fails = nullptr;
    EXPECT_DOUBLE_EQ(node<Float>("Gain").get().value(), gain);
    EXPECT_DOUBLE_EQ(node<Float>("BlackLevel").get().value(), black_level);
    EXPECT_DOUBLE_EQ(node<Float>("BalanceRatio").get().value(), ratio);
    EXPECT_DOUBLE_EQ(node<Float>("ExposureTime").get().value(), exposure);
    device->registers().attach(nullptr);
}

TEST_F(PlayerOneRegisters, XmlTakesTheNameAndGainOfTheModel)
{
    Model model = SATURN_C_SQR;
    model.name = "Other";
    model.gain_max = 300;
    std::string const xml = Registers{model, device->requests(), {}}.xml();
    EXPECT_NE(xml.find("ModelName=\"Other\" VendorName=\"PlayerOne\""), std::string::npos);
    auto parsed = NodeMap::parse(xml, *device);
    ASSERT_TRUE(parsed) << parsed.error().message();
    EXPECT_EQ(parsed->get<Float>("Gain")->max(), 30.0);
}

TEST_F(PlayerOneRegisters, TheFrameRateReadsBackWhatALongExposureCannotReach)
{
    ASSERT_TRUE(node<Boolean>("AcquisitionFrameRateEnable").set(true));
    ASSERT_TRUE(node<Float>("ExposureTime").set(4'000'000.0));
    Float& rate = node<Float>("AcquisitionFrameRate");
    auto saved = rate.get();
    ASSERT_TRUE(saved);
    EXPECT_GE(*saved, rate.min().value());
    EXPECT_TRUE(rate.set(*saved));
    EXPECT_EQ(node<Float>("AcquisitionResultingFrameRate").get(), 0.25);
}

TEST_F(PlayerOneRegisters, PixelFormatEntriesComeFromTheModel)
{
    static Model const green_first = []
    {
        Model model = SATURN_C_SQR;
        model.pixel_format_8bit = pfnc::BayerGR8;
        model.pixel_format_16bit = pfnc::BayerGR16;
        return model;
    }();
    open_camera(green_first, "Player One", "Saturn-C SQR");
    Enumeration& format = node<Enumeration>("PixelFormat");
    EXPECT_EQ(format.get(), "BayerGR8");
    EXPECT_TRUE(format.set("BayerGR16"));
    EXPECT_EQ(format.get(), "BayerGR16");
}
