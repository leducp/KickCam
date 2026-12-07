#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include <zlib.h>

#include <bit>
#include <cmath>
#include <limits>
#include <vector>

#include "kickcam/bytes.h"
#include "realsense/Monitor.h"
#include "realsense/Tables.h"
#include "FakeMonitor.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::realsense;
using testing::ElementsAre;
using testing::FloatNear;

namespace
{
    std::vector<uint32_t> sizes_of(std::vector<Intrinsics> const& modes)
    {
        std::vector<uint32_t> sizes;
        for (Intrinsics const& mode : modes)
        {
            sizes.push_back(mode.width * 10000 + mode.height);
        }
        return sizes;
    }
}

TEST(RealSenseTables, DepthModesAndTheTwoDerivedOnes)
{
    auto depth = parse_depth(depth_table());
    ASSERT_TRUE(depth) << depth.error().message();
    EXPECT_EQ(depth->baseline, -95.0f);
    EXPECT_THAT(sizes_of(depth->modes), ElementsAre(19201080, 8480480, 2560144, 8480100));
    Intrinsics const& strip = depth->modes[3];
    EXPECT_EQ(strip.fx, 430.0f);
    EXPECT_EQ(strip.ppx, 424.0f);
    EXPECT_EQ(strip.ppy, 50.0f);
    Intrinsics const& crop = depth->modes[2];
    EXPECT_EQ(crop.fx, 1000.0f);
    EXPECT_EQ(crop.ppx, 128.0f);
    EXPECT_EQ(crop.ppy, 72.0f);
    EXPECT_THAT(crop.distortion, ElementsAre(0.0f, 0.0f, 0.0f, 0.0f, 0.0f));
}

TEST(RealSenseTables, DamagedTablesAreRefused)
{
    std::vector<uint8_t> damaged = depth_table();
    damaged[300] ^= 0x01;
    EXPECT_EQ(error_of(parse_depth(damaged)), Errc::protocol_error);
    EXPECT_EQ(error_of(parse_depth(color_table())), Errc::protocol_error);
    std::vector<uint8_t> const whole = depth_table();
    EXPECT_EQ(error_of(parse_depth(std::span{whole}.first(400))), Errc::protocol_error);
    EXPECT_EQ(error_of(parse_depth(std::span{whole}.first(10))), Errc::protocol_error);
    EXPECT_EQ(error_of(parse_color(table(COLOR_TABLE, 200, [](std::vector<uint8_t>&) {}))), Errc::protocol_error);
}

TEST(RealSenseTables, ColorModesAreCropsOfTheCalibrationSize)
{
    auto color = parse_color(color_table());
    ASSERT_TRUE(color) << color.error().message();
    EXPECT_EQ(color->width, 1280u);
    EXPECT_EQ(color->height, 800u);

    Intrinsics const native = color_intrinsics(*color, 1280, 800);
    EXPECT_FLOAT_EQ(native.fx, 640.0f);
    EXPECT_FLOAT_EQ(native.fy, 640.0f);
    EXPECT_FLOAT_EQ(native.ppx, 646.4f);
    EXPECT_FLOAT_EQ(native.ppy, 392.0f);
    EXPECT_THAT(native.distortion, ElementsAre(0.1f, 0.2f, FloatNear(0.3f, 1e-6f), 0.4f, 0.5f));

    Intrinsics const wide = color_intrinsics(*color, 1280, 720);
    EXPECT_FLOAT_EQ(wide.fx, 640.0f);
    EXPECT_FLOAT_EQ(wide.fy, 640.0f);
    EXPECT_FLOAT_EQ(wide.ppx, 646.4f);
    EXPECT_FLOAT_EQ(wide.ppy, 352.0f);

    Intrinsics const narrow = color_intrinsics(*color, 640, 480);
    EXPECT_FLOAT_EQ(narrow.fx, 384.0f);
    EXPECT_FLOAT_EQ(narrow.fy, 384.0f);
    EXPECT_FLOAT_EQ(narrow.ppx, 323.84f);
    EXPECT_FLOAT_EQ(narrow.ppy, 235.2f);
}

TEST(RealSenseTables, DepthToColorIsRowMajorInMetres)
{
    auto color = parse_color(color_table());
    ASSERT_TRUE(color);
    EXPECT_THAT(color->depth_to_color.rotation, ElementsAre(1.0f, -0.1f, 0.0f, 0.1f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f));
    EXPECT_THAT(color->depth_to_color.translation, ElementsAre(FloatNear(0.059f, 1e-7f), FloatNear(-0.0005f, 1e-9f), FloatNear(-0.00025f, 1e-9f)));
}

TEST(RealSenseTables, FirmwareAndDepthUnits)
{
    std::vector<uint8_t> gvd(272);
    gvd[12] = 10;
    gvd[13] = 0;
    gvd[14] = 17;
    gvd[15] = 5;
    EXPECT_EQ(firmware_of(gvd), "5.17.0.10");
    EXPECT_EQ(error_of(firmware_of(std::span{gvd}.first(15))), Errc::protocol_error);

    std::vector<uint8_t> const on{1};
    std::vector<uint8_t> const off{0};
    EXPECT_EQ(advanced_mode(on), true);
    EXPECT_EQ(advanced_mode(off), false);
    EXPECT_EQ(error_of(advanced_mode({})), Errc::protocol_error);

    std::vector<uint8_t> const units{0x64, 0x00, 0x00, 0x00, 0, 0, 0, 0};
    EXPECT_FLOAT_EQ(depth_units(units).value_or(0.0f), 0.0001f);
    EXPECT_EQ(error_of(depth_units(std::span{units}.first(3))), Errc::protocol_error);
}

TEST(RealSenseTables, ValuesThatWouldPoisonTheCalibrationAreRefused)
{
    EXPECT_EQ(error_of(parse_depth(depth_table(0.0f))), Errc::protocol_error);
    EXPECT_EQ(error_of(parse_depth(depth_table(std::nanf("")))), Errc::protocol_error);
    std::vector<uint8_t> const odd_slot = table(COEFFICIENTS_TABLE, 512, [](std::vector<uint8_t>& bytes)
    {
        put(bytes, 160, -95.0f);
        put(bytes, 256 + 16 * 3, 430.0f);
        put(bytes, 256 + 16 * 3 + 4, 430.0f);
        put(bytes, 256 + 16 * 3 + 8, std::numeric_limits<float>::infinity());
    });
    auto depth = parse_depth(odd_slot);
    ASSERT_TRUE(depth);
    EXPECT_TRUE(depth->modes.empty());

    auto altered = [](std::size_t offset, float value)
    {
        std::vector<uint8_t> bytes = color_table();
        put(bytes, offset, value);
        return table(COLOR_TABLE, 256, [&](std::vector<uint8_t>& fresh) { fresh = bytes; });
    };
    EXPECT_TRUE(parse_color(altered(52, 0.1f)));
    EXPECT_EQ(error_of(parse_color(altered(52, std::nanf("")))), Errc::protocol_error);
    EXPECT_EQ(error_of(parse_color(altered(16, 0.0f))), Errc::protocol_error);
    EXPECT_EQ(error_of(parse_color(altered(220, std::numeric_limits<float>::infinity()))), Errc::protocol_error);
    std::vector<uint8_t> unsized = color_table();
    store<std::endian::little>(&unsized[144], uint16_t{0});
    EXPECT_EQ(error_of(parse_color(table(COLOR_TABLE, 256, [&](std::vector<uint8_t>& fresh) { fresh = unsized; }))), Errc::protocol_error);

    std::vector<uint8_t> const none{0, 0, 0, 0};
    EXPECT_EQ(error_of(depth_units(none)), Errc::protocol_error);
}
