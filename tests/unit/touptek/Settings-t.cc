#include <gtest/gtest.h>

#include <array>

#include "kickcam/PixelFormat.h"
#include "touptek/Settings.h"

using namespace kickcam;
using namespace kickcam::touptek;

namespace
{
    struct Example
    {
        double exposure;
        uint32_t frame_length;
        uint32_t shutter;
    };

    // Full resolution, 8-bit.
    constexpr std::array<Example, 7> EXAMPLES
    {{
        {244, 2108, 2077}, {10'000, 2108, 846}, {16'000, 2108, 89}, {20'000, 2531, 8}, {100'000, 12'625, 8}, {1'000'000, 126'176, 8},
        {5'000'000, 630'849, 8},
    }};
}

TEST(TouptekSettings, ExposureGivesTheRecordedFrameLengthAndShutter)
{
    Settings settings = defaults(ALTAIR_178C3);
    for (Example const& example : EXAMPLES)
    {
        settings.exposure = example.exposure;
        Timing const t = timing(ALTAIR_178C3, settings);
        EXPECT_EQ(t.line_period, 214);
        EXPECT_EQ(t.frame_length, example.frame_length) << example.exposure;
        EXPECT_EQ(t.shutter, example.shutter) << example.exposure;
    }
}

TEST(TouptekSettings, MinimumFrameLengthFollowsTheWindowAtFullResolution)
{
    Settings settings = defaults(ALTAIR_178C3);
    settings.exposure = 244;
    for (auto [height, lines] : std::array<std::array<uint32_t, 2>, 6>{{{2048, 2108}, {1080, 1140}, {600, 660}, {480, 540}, {200, 260}, {40, 100}}})
    {
        settings.height = height;
        EXPECT_EQ(timing(ALTAIR_178C3, settings).frame_length, lines);
    }
    settings.binning = 2;
    settings.height = 40;
    EXPECT_EQ(timing(ALTAIR_178C3, settings).frame_length, 2200u);
    EXPECT_EQ(timing(ALTAIR_178C3, settings).line_period, 210);
}

TEST(TouptekSettings, FullWindowRatesMatchTheMaximums)
{
    Settings settings = defaults(ALTAIR_178C3);
    settings.exposure = 1000;
    EXPECT_NEAR(frame_rate(ALTAIR_178C3, settings), 59.85, 0.01);
    settings.pixel_format = pfnc::BayerRG16;
    EXPECT_EQ(timing(ALTAIR_178C3, settings).line_period, 428);
    EXPECT_NEAR(frame_rate(ALTAIR_178C3, settings), 29.93, 0.01);
    settings.binning = 2;
    EXPECT_NEAR(frame_rate(ALTAIR_178C3, settings), 58.44, 0.01);
}

TEST(TouptekSettings, ModesAndPayloads)
{
    Settings settings = defaults(ALTAIR_178C3);
    EXPECT_EQ(mode_of(ALTAIR_178C3, settings), Mode::full_8bit);
    EXPECT_EQ(payload_size(ALTAIR_178C3, settings), 6'225'920u);
    settings.pixel_format = pfnc::BayerRG16;
    EXPECT_EQ(mode_of(ALTAIR_178C3, settings), Mode::full_16bit);
    EXPECT_EQ(payload_size(ALTAIR_178C3, settings), 12'451'840u);
    settings.binning = 2;
    settings.width = width_max(ALTAIR_178C3, 2);
    settings.height = height_max(ALTAIR_178C3, 2);
    EXPECT_EQ(mode_of(ALTAIR_178C3, settings), Mode::binned_16bit);
    EXPECT_EQ(payload_size(ALTAIR_178C3, settings), 3'112'960u);
    settings.pixel_format = pfnc::BayerRG8;
    EXPECT_EQ(mode_of(ALTAIR_178C3, settings), Mode::binned_8bit);
    EXPECT_EQ(settings.width, 1520u);
    EXPECT_EQ(settings.height, 1024u);
    EXPECT_EQ(offset_x_step(ALTAIR_178C3, 1), 4u);
    EXPECT_EQ(offset_x_step(ALTAIR_178C3, 2), 80u);
}

TEST(TouptekSettings, BlackLevelIsWrittenInTheReadoutUnits)
{
    Settings settings = defaults(ALTAIR_178C3);
    settings.black_level = 1280;
    EXPECT_EQ(black_level_code(ALTAIR_178C3, settings), 80); // 10-bit readout
    settings.pixel_format = pfnc::BayerRG16;
    EXPECT_EQ(black_level_code(ALTAIR_178C3, settings), 1280);
    settings.pixel_format = pfnc::BayerRG8;
    settings.binning = 2;
    EXPECT_EQ(black_level_code(ALTAIR_178C3, settings), 1280);
}

TEST(TouptekSettings, KnownModelsMatchOnVendorAndProduct)
{
    EXPECT_EQ(model_of(0x16d0, 0x0d80), &ALTAIR_178C3);
    EXPECT_EQ(model_of(0x16d0, 0x0d81), nullptr);
    EXPECT_EQ(model_of(0x16d1, 0x0d80), nullptr);
    EXPECT_EQ(ALTAIR_178C3.init[ALTAIR_178C3.init_pause].reg, 0x310c);
    EXPECT_EQ(ALTAIR_178C3.init.back().reg, 0x33da);
}
