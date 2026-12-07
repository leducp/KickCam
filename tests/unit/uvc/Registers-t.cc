#include <gtest/gtest.h>

#include <array>
#include <bit>

#include "kickcam/PixelFormat.h"
#include "kickcam/bytes.h"
#include "helpers.h"

using namespace kickcam;
using namespace kickcam::genapi;
using namespace kickcam::uvc;

class RegistersTest : public UvcTest
{
protected:
    result<uint32_t> read32(uint64_t where)
    {
        std::array<uint8_t, 4> data{};
        auto done = registers->read(where, data);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        return load<std::endian::little, uint32_t>(data.data());
    }

    result<void> write32(uint64_t where, uint32_t value)
    {
        std::array<uint8_t, 4> data{};
        store<std::endian::little>(data.data(), value);
        return registers->write(where, data);
    }
};

TEST_F(RegistersTest, ExposureTimeMovesHundredsOfMicroseconds)
{
    backend.values[webcam_control::EXPOSURE_TIME] = 333;
    ASSERT_TRUE(open(webcam(), {MJPG, 1280, 720, {1, 30}}));
    auto exposure = map->get<Float>("ExposureTime");
    EXPECT_EQ(exposure->get(), 33300.0);
    EXPECT_TRUE(exposure->set(15600.0));
    EXPECT_EQ(backend.values[webcam_control::EXPOSURE_TIME], 156);
    EXPECT_TRUE(exposure->set(15649.0));
    EXPECT_EQ(backend.values[webcam_control::EXPOSURE_TIME], 156);
    EXPECT_EQ(error_of(exposure->set(50.0)), Errc::out_of_range);

    EXPECT_TRUE(map->get<Float>("Gamma")->set(2.2));
    EXPECT_EQ(backend.values[webcam_control::GAMMA], 220);
}

TEST_F(RegistersTest, ExposureAutoMapsTheMenu)
{
    backend.values[webcam_control::AUTO_EXPOSURE] = exposure_mode::APERTURE_PRIORITY;
    ASSERT_TRUE(open(webcam(), {MJPG, 1280, 720, {1, 30}}));
    auto exposure_auto = map->get<Enumeration>("ExposureAuto");
    EXPECT_EQ(exposure_auto->get(), "Continuous");
    EXPECT_TRUE(exposure_auto->set("Off"));
    EXPECT_EQ(backend.values[webcam_control::AUTO_EXPOSURE], exposure_mode::MANUAL);

    EXPECT_TRUE(map->get<Enumeration>("BalanceWhiteAuto")->set("Continuous"));
    EXPECT_EQ(backend.values[webcam_control::WHITE_BALANCE_AUTOMATIC], 1);
    EXPECT_TRUE(map->get<Enumeration>("PowerLineFrequency")->set("Value60Hz"));
    EXPECT_EQ(backend.values[webcam_control::POWER_LINE_FREQUENCY], 2);
    backend.values[webcam_control::BRIGHTNESS] = -12;
    EXPECT_EQ(map->get<Integer>("Brightness")->get(), -12);
}

TEST_F(RegistersTest, WidthKeepsTheClosestHeight)
{
    ASSERT_TRUE(open(webcam(), {MJPG, 1280, 720, {1, 30}}));
    auto width = map->get<Integer>("Width");
    auto height = map->get<Integer>("Height");
    EXPECT_TRUE(width->set(640));
    EXPECT_EQ(backend.current.width, 640);
    EXPECT_EQ(backend.current.height, 480);
    EXPECT_EQ(backend.current.native, MJPG);
    EXPECT_EQ(backend.current.interval, (Interval{1, 30}));

    EXPECT_TRUE(height->set(360));
    EXPECT_EQ(backend.current.width, 640);
    EXPECT_EQ(backend.current.height, 360);

    EXPECT_TRUE(height->set(1944));
    EXPECT_EQ(backend.current.width, 2592);

    int const set_modes = backend.set_modes;
    EXPECT_EQ(error_of(width->set(1000)), Errc::out_of_range);
    EXPECT_EQ(error_of(height->set(100)), Errc::out_of_range);
    EXPECT_EQ(backend.set_modes, set_modes);
}

TEST_F(RegistersTest, PixelFormatKeepsOrSnapsTheSize)
{
    ASSERT_TRUE(open(webcam(), {MJPG, 640, 360, {1, 30}}));
    auto pixel_format = map->get<Enumeration>("PixelFormat");
    EXPECT_TRUE(pixel_format->set("YUV422_8"));
    EXPECT_EQ(backend.current.native, YUYV);
    EXPECT_EQ(backend.current.width, 640);
    EXPECT_EQ(backend.current.height, 360);

    EXPECT_TRUE(pixel_format->set("JPEG"));
    EXPECT_TRUE(map->get<Enumeration>("FrameSize")->set("Size1920x1080"));
    EXPECT_EQ(map->get<Integer>("WidthMax")->get(), 2592);

    EXPECT_TRUE(pixel_format->set("YUV422_8"));
    EXPECT_EQ(backend.current.width, 640);
    EXPECT_EQ(backend.current.height, 480);
    EXPECT_EQ(map->get<Integer>("WidthMax")->get(), 640);
    EXPECT_EQ(map->get<Integer>("Height")->min(), 360);

    EXPECT_EQ(error_of(write32(registers->address("PixelFormat"), pfnc::Mono8)), Errc::out_of_range);
    EXPECT_EQ(error_of(write32(registers->address("PixelFormat"), 0)), Errc::out_of_range);
}

TEST_F(RegistersTest, PixelFormatSnapsAModeLargerThanAnySize)
{
    ASSERT_TRUE(open(webcam(), {YUYV, 0xFFFFFFFF, 0xFFFFFFFF, {1, 30}}));
    EXPECT_TRUE(map->get<Enumeration>("PixelFormat")->set("JPEG"));
    EXPECT_EQ(backend.current.width, 2592);
    EXPECT_EQ(backend.current.height, 1944);
}

TEST_F(RegistersTest, InfraredSelectsTheFirstGrey)
{
    ASSERT_TRUE(open(d455_infrared(), {UYVY, 1280, 800, {1, 15}}));
    EXPECT_TRUE(map->get<Enumeration>("PixelFormat")->set("Mono8"));
    EXPECT_EQ(backend.current.native, GREY);
    EXPECT_EQ(backend.current.width, 1280);
    EXPECT_EQ(backend.current.interval, (Interval{1, 15}));

    // A mode outside the selectable formats reads as the only size it has.
    backend.current = {Y8I, 320, 200, {1, 30}};
    EXPECT_EQ(read32(registers->address("PixelFormat")), 0);
    EXPECT_EQ(map->get<Integer>("WidthMax")->get(), 320);
    EXPECT_EQ(map->get<Integer>("Width")->min(), 320);
    EXPECT_EQ(error_of(map->get<Integer>("Width")->set(320)), Errc::out_of_range);
    EXPECT_TRUE(map->get<Enumeration>("PixelFormat")->set("YUV422_8_UYVY"));
    EXPECT_EQ(backend.current.native, UYVY);
    EXPECT_EQ(backend.current.width, 640);
}

TEST_F(RegistersTest, FrameRateTakesTheNearestInterval)
{
    ASSERT_TRUE(open(d455_depth(), {Z16, 848, 480, {1, 30}}));
    auto rate = map->get<Float>("AcquisitionFrameRate");
    EXPECT_TRUE(rate->set(50.0));
    EXPECT_EQ(backend.current.interval, (Interval{1, 60}));
    EXPECT_EQ(rate->get(), 60.0);
    EXPECT_TRUE(rate->set(10.1));
    EXPECT_EQ(backend.current.interval, (Interval{1, 15}));
    EXPECT_EQ(error_of(rate->set(120.0)), Errc::out_of_range);

    // A new size keeps the nearest rate it has.
    EXPECT_TRUE(map->get<Enumeration>("FrameSize")->set("Size1280x720"));
    EXPECT_EQ(backend.current.interval, (Interval{1, 15}));
    EXPECT_EQ(rate->max(), 30.0);
    EXPECT_TRUE(map->get<Enumeration>("FrameSize")->set("Size848x100"));
    EXPECT_EQ(backend.current.interval, (Interval{1, 100}));
    EXPECT_EQ(rate->min(), 100.0);

    std::array<uint8_t, 8> data{};
    store<std::endian::little>(data, std::bit_cast<uint64_t>(-1.0));
    EXPECT_EQ(error_of(registers->write(registers->address("AcquisitionFrameRate"), data)), Errc::out_of_range);
}

TEST_F(RegistersTest, AcquisitionLocksTheFormat)
{
    ASSERT_TRUE(open(webcam(), {MJPG, 1280, 720, {1, 30}}));
    EXPECT_TRUE(map->get<Command>("AcquisitionStart")->execute());
    EXPECT_TRUE(backend.streaming);
    EXPECT_EQ(map->get<Integer>("TLParamsLocked")->get(), 1);
    EXPECT_EQ(map->get<Integer>("Width")->access(), Access::RO);
    EXPECT_EQ(error_of(map->get<Integer>("Width")->set(640)), Errc::locked);
    EXPECT_EQ(error_of(map->get<Enumeration>("PixelFormat")->set("YUV422_8")), Errc::locked);
    EXPECT_EQ(error_of(map->get<Float>("AcquisitionFrameRate")->set(30.0)), Errc::locked);
    EXPECT_EQ(error_of(write32(registers->address("Width"), 640)), Errc::locked);
    EXPECT_EQ(error_of(write32(registers->address("FrameSize"), (640 << 16) | 480)), Errc::locked);
    EXPECT_TRUE(map->get<Integer>("Brightness")->set(3));

    EXPECT_TRUE(map->get<Command>("AcquisitionStop")->execute());
    EXPECT_FALSE(backend.streaming);
    EXPECT_EQ(map->get<Integer>("TLParamsLocked")->get(), 0);
    EXPECT_TRUE(map->get<Integer>("Width")->set(640));
}

TEST_F(RegistersTest, FailedModeChangeRestoresTheMode)
{
    ASSERT_TRUE(open(webcam(), {MJPG, 1280, 720, {1, 30}}));
    backend.write_failure = std::make_error_code(std::errc::io_error);
    EXPECT_EQ(error_of(map->get<Enumeration>("FrameSize")->set("Size640x480")), Errc::device_error);
    EXPECT_EQ(backend.current.width, 1280u);
    EXPECT_EQ(backend.current.height, 720u);
}

TEST(Registers, ModelMustFitTheRegisterSpace)
{
    EXPECT_TRUE(fits(webcam()));
    Model wide = webcam();
    wide.formats[0].sizes.push_back({0x10000, 480, {}});
    EXPECT_FALSE(fits(wide));
    Model crowded = webcam();
    crowded.controls.resize(FEATURES_MAX, crowded.controls[0]);
    EXPECT_FALSE(fits(crowded));
}

TEST_F(RegistersTest, OnlyExactAccessesSucceed)
{
    ASSERT_TRUE(open(webcam(), {MJPG, 1280, 720, {1, 30}}));
    std::array<uint8_t, 8> eight{};
    std::array<uint8_t, 4> four{};
    std::array<uint8_t, 2> two{};
    uint64_t const width = registers->address("Width");
    uint64_t const brightness = registers->address("Brightness");
    EXPECT_TRUE(registers->read(width, four));
    EXPECT_EQ(error_of(registers->read(width, eight)), Errc::invalid_address);
    EXPECT_EQ(error_of(registers->read(width + 2, two)), Errc::invalid_address);
    EXPECT_EQ(error_of(registers->read(registers->address("AcquisitionFrameRate"), four)), Errc::invalid_address);
    EXPECT_EQ(error_of(registers->read(registers->address("AcquisitionFrameRate") + 4, four)), Errc::invalid_address);
    EXPECT_EQ(error_of(registers->read(registers->address("DeviceSerialNumber"), four)), Errc::invalid_address);
    EXPECT_TRUE(registers->read(registers->address("Uvc_FrameSize4Available"), four));
    EXPECT_EQ(error_of(registers->read(registers->address("ExposureTime") + 16, four)), Errc::invalid_address);
    EXPECT_EQ(error_of(registers->read(brightness + 4, four)), Errc::invalid_address);
    EXPECT_EQ(error_of(registers->read(brightness, eight)), Errc::invalid_address);

    EXPECT_EQ(error_of(write32(registers->address("WidthMax"), 1)), Errc::not_writable);
    EXPECT_EQ(error_of(write32(brightness + 8, 1)), Errc::not_writable);
    EXPECT_EQ(error_of(read32(registers->address("AcquisitionStart"))), Errc::not_readable);
    EXPECT_EQ(read32(registers->address("FrameSize")), (1280u << 16) | 720);
}

TEST_F(RegistersTest, BackendErrorsMapToKickCamErrors)
{
    ASSERT_TRUE(open(webcam(), {MJPG, 1280, 720, {1, 30}}));
    auto brightness = map->get<Integer>("Brightness");
    backend.failure = std::make_error_code(std::errc::no_such_device);
    EXPECT_EQ(error_of(map->get<Integer>("Width")->get()), Errc::device_lost);
    EXPECT_EQ(error_of(brightness->get()), Errc::device_lost);

    uint64_t const control = registers->address("Brightness");
    backend.failure = std::make_error_code(std::errc::permission_denied);
    EXPECT_EQ(error_of(read32(control)), Errc::not_readable);
    backend.failure = {};
    backend.write_failure = std::make_error_code(std::errc::permission_denied);
    EXPECT_EQ(error_of(write32(control, 1)), Errc::locked);
    backend.write_failure = {};

    backend.failure = std::make_error_code(std::errc::invalid_argument);
    EXPECT_EQ(error_of(write32(control, 1)), Errc::out_of_range);
    backend.failure = std::make_error_code(std::errc::result_out_of_range);
    EXPECT_EQ(error_of(write32(control, 1)), Errc::out_of_range);

    backend.failure = std::make_error_code(std::errc::device_or_resource_busy);
    EXPECT_EQ(error_of(map->get<Command>("AcquisitionStart")->execute()), Errc::access_denied);

    backend.failure = std::make_error_code(std::errc::io_error);
    EXPECT_EQ(error_of(map->get<Integer>("PayloadSize")->get()), Errc::device_error);

    backend.failure = Errc::timeout;
    EXPECT_EQ(error_of(brightness->get()), Errc::timeout);
}
