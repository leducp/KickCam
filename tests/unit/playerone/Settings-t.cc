#include <gtest/gtest.h>

#include <cmath>

#include "kickcam/PixelFormat.h"
#include "playerone/Settings.h"

using namespace kickcam;
using namespace kickcam::playerone;

namespace
{
    Settings full(uint32_t pixel_format, double exposure)
    {
        Settings settings = defaults(SATURN_C_SQR);
        settings.pixel_format = pixel_format;
        settings.exposure = exposure;
        return settings;
    }
}

TEST(PlayerOneSettings, TimingMatchesTheMeasuredFrames)
{
    Timing timing8 = timing(SATURN_C_SQR, full(pfnc::BayerRG8, 10'000.0));
    EXPECT_EQ(timing8.line_period, 155);
    EXPECT_EQ(timing8.frame_length, 3159u);
    EXPECT_EQ(timing8.shutter, 0x3a6);
    EXPECT_EQ(timing8.ticks, 0x61au);
    EXPECT_FALSE(timing8.long_exposure);

    Timing timing16 = timing(SATURN_C_SQR, full(pfnc::BayerRG16, 10'000.0));
    EXPECT_EQ(timing16.line_period, 337);
    EXPECT_EQ(timing16.frame_length, 0xbe2u);
    EXPECT_EQ(timing16.shutter, 0x4c8);

    Timing medium = timing(SATURN_C_SQR, full(pfnc::BayerRG16, 1'500'000.0));
    EXPECT_EQ(medium.frame_length, 0x15bbeu);
    EXPECT_EQ(medium.shutter, 2);
    EXPECT_EQ(medium.ticks, 0x39387u);

    Timing const almost = timing(SATURN_C_SQR, full(pfnc::BayerRG16, 1'999'999.0));
    EXPECT_FALSE(almost.long_exposure);
    Timing const long_exposure = timing(SATURN_C_SQR, full(pfnc::BayerRG16, 2'000'000.0));
    EXPECT_TRUE(long_exposure.long_exposure);
    EXPECT_EQ(long_exposure.shutter, 2);
    EXPECT_EQ(long_exposure.frame_length, 3042u);
}

TEST(PlayerOneSettings, ThroughputSetsTheFrameFloor)
{
    Settings settings = full(pfnc::BayerRG8, 10'000.0);
    settings.throughput = 100;
    EXPECT_EQ(timing(SATURN_C_SQR, settings).frame_length, 3042u);
    settings.throughput = 75;
    EXPECT_EQ(timing(SATURN_C_SQR, settings).frame_length, 3791u);
    settings.throughput = 60;
    EXPECT_NEAR(timing(SATURN_C_SQR, settings).frame_length, 4739, 2);

    EXPECT_EQ(pacing(100), 0x0007);
    EXPECT_EQ(pacing(90), 0x0023);
    EXPECT_EQ(pacing(50), 0x010d);
    EXPECT_EQ(pacing(80), 7 + 262 * 20 / 80);
}

TEST(PlayerOneSettings, FrameRateCapsTheFrameLength)
{
    Settings settings = full(pfnc::BayerRG16, 1'000.0);
    settings.width = 1920;
    settings.height = 1080;
    settings.rate_enabled = true;
    settings.rate = 20.0;
    EXPECT_EQ(timing(SATURN_C_SQR, settings).frame_length, static_cast<uint32_t>(2e7 / (20.0 * 337)));
}

TEST(PlayerOneSettings, FrameRateIsWhatTheTimingGives)
{
    Settings settings = full(pfnc::BayerRG8, 10'000.0);
    EXPECT_NEAR(frame_rate(SATURN_C_SQR, settings), 2e7 / (3159 * 155), 1e-9);
    EXPECT_NEAR(frame_rate(SATURN_C_SQR, full(pfnc::BayerRG16, 10'000.0)), 2e7 / (3042 * 337), 1e-9);
    settings.exposure = 100'000.0;
    EXPECT_NEAR(frame_rate(SATURN_C_SQR, settings), 2e7 / (12904 * 155), 1e-9);

    settings.rate_enabled = true;
    settings.rate = 5.0;
    EXPECT_EQ(frame_rate(SATURN_C_SQR, settings), 5.0);
    settings.rate = 50.0;
    EXPECT_NEAR(frame_rate(SATURN_C_SQR, settings), 2e7 / (12904 * 155), 1e-9);

    settings.exposure = 4'000'000.0;
    EXPECT_EQ(frame_rate(SATURN_C_SQR, settings), 0.25);
}

TEST(PlayerOneSettings, NarrowWindowsUseTheShortLine)
{
    Settings settings = full(pfnc::BayerRG8, 10'000.0);
    settings.width = 2400;
    EXPECT_EQ(timing(SATURN_C_SQR, settings).line_period, 143);
    settings.width = 1200;
    settings.binning = 2;
    EXPECT_EQ(timing(SATURN_C_SQR, settings).line_period, 143);
    settings.width = 2404;
    settings.binning = 1;
    EXPECT_EQ(timing(SATURN_C_SQR, settings).line_period, 155);
}

TEST(PlayerOneSettings, LowNoiseShutterIsTheRemainder)
{
    Settings settings = full(pfnc::BayerRG16, 10'000.0);
    settings.mode = SensorMode::low_noise;
    Timing const low_noise = timing(SATURN_C_SQR, settings);
    EXPECT_EQ(low_noise.line_period, 720);
    uint32_t const lines = static_cast<uint32_t>(std::llround(20.0 * 10'000.0 / 720));
    EXPECT_EQ(low_noise.shutter, low_noise.frame_length - lines);
}

TEST(PlayerOneSettings, GainCodesMatchTheRecordedPoints)
{
    EXPECT_EQ(gain_writes(SATURN_C_SQR, 0).code, 0x04ab);
    EXPECT_EQ(gain_writes(SATURN_C_SQR, 100).code, 0x08d9);
    EXPECT_EQ(gain_writes(SATURN_C_SQR, 125).code, 0x0000);
    EXPECT_EQ(gain_writes(SATURN_C_SQR, 300).code, 0x0ddc);
    EXPECT_EQ(gain_writes(SATURN_C_SQR, 600).code, 0x0fed);

    EXPECT_EQ(gain_writes(SATURN_C_SQR, 89).k, 0x08);
    EXPECT_EQ(gain_writes(SATURN_C_SQR, 90).k, 0x0a);
    EXPECT_EQ(gain_writes(SATURN_C_SQR, 184).k, 0x08);
    EXPECT_EQ(gain_writes(SATURN_C_SQR, 185).k, 0x0a);
    EXPECT_EQ(gain_writes(SATURN_C_SQR, 304).k, 0x0a);
    GainWrites const high = gain_writes(SATURN_C_SQR, 305);
    EXPECT_EQ(high.k, 0x0c);
    EXPECT_EQ(high.m, 0x05);
    EXPECT_EQ(high.q1, 0x21);
    EXPECT_EQ(high.q2, 0x2b);
    EXPECT_EQ(gain_writes(SATURN_C_SQR, 4).attenuation, 0x22);
    EXPECT_EQ(gain_writes(SATURN_C_SQR, 5).attenuation, 0x11);
    EXPECT_EQ(gain_writes(SATURN_C_SQR, 30).attenuation, 0x00);
    EXPECT_EQ(gain_writes(SATURN_C_SQR, 125).m, 0x01);
}

TEST(PlayerOneSettings, GeometryLimitsFollowTheBinning)
{
    EXPECT_EQ(width_max(SATURN_C_SQR, 1), 3008u);
    EXPECT_EQ(width_max(SATURN_C_SQR, 3), 1000u);
    EXPECT_EQ(height_max(SATURN_C_SQR, 3), 1002u);
    EXPECT_EQ(width_max(SATURN_C_SQR, 4), 752u);
    EXPECT_EQ(offset_x_increment(1), 16u);
    EXPECT_EQ(offset_x_increment(2), 8u);
    EXPECT_EQ(offset_x_increment(3), 16u);
    EXPECT_EQ(offset_x_increment(4), 4u);

    Settings settings = defaults(SATURN_C_SQR);
    EXPECT_EQ(payload_size(SATURN_C_SQR, settings), 3008u * 3008u);
    settings.pixel_format = pfnc::BayerRG16;
    EXPECT_EQ(payload_size(SATURN_C_SQR, settings), 3008u * 3008u * 2);
    settings.black_level = 35;
    EXPECT_EQ(black_level_code(SATURN_C_SQR, settings), 35);
    settings.pixel_format = pfnc::BayerRG8;
    EXPECT_EQ(black_level_code(SATURN_C_SQR, settings), 8);
}
