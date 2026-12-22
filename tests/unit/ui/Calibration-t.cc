#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <vector>

#include "Calibration.h"
#include "kickcam/PixelFormat.h"

using namespace kickcam;
using namespace kickcam::ui;

namespace
{
    constexpr uint32_t WIDTH = 640;
    constexpr uint32_t HEIGHT = 480;

    double linear(uint8_t code)
    {
        double const v = code / 255.0;
        if (v <= 0.04045)
        {
            return v / 12.92;
        }
        return std::pow((v + 0.055) / 1.055, 2.4);
    }

    // A BayerRG8 frame of the chart filling most of the frame, its colours scaled by a camera tint.
    std::vector<uint8_t> chart(std::array<double, 3> const& tint)
    {
        std::vector<uint8_t> frame(std::size_t{WIDTH} * HEIGHT, 6);
        double const pitch = 90.0;
        double const left = (WIDTH - 6.0 * pitch) / 2.0;
        double const top = (HEIGHT - 4.0 * pitch) / 2.0;
        for (uint32_t y = 0; y < HEIGHT; ++y)
        {
            for (uint32_t x = 0; x < WIDTH; ++x)
            {
                double const column = (x - left) / pitch;
                double const row = (y - top) / pitch;
                if (column < 0.0 or column >= 6.0 or row < 0.0 or row >= 4.0)
                {
                    continue;
                }
                double const inside_x = column - std::floor(column);
                double const inside_y = row - std::floor(row);
                if (inside_x < 0.1 or inside_x > 0.9 or inside_y < 0.1 or inside_y > 0.9)
                {
                    continue;
                }
                std::size_t const patch = static_cast<std::size_t>(row) * 6 + static_cast<std::size_t>(column);
                std::size_t channel = 1; // RG / GB
                if (y % 2 == 0 and x % 2 == 0)
                {
                    channel = 0;
                }
                else if (y % 2 == 1 and x % 2 == 1)
                {
                    channel = 2;
                }
                double const value = 0.8 * tint[channel] * linear(processing::CHECKER_SRGB[patch][channel]);
                frame[std::size_t{y} * WIDTH + x] = static_cast<uint8_t>(std::lround(std::min(value, 1.0) * 255.0));
            }
        }
        return frame;
    }

    Frame bayer(std::vector<uint8_t>& pixels)
    {
        Frame frame{};
        frame.buffer = pixels;
        frame.size = pixels.size();
        frame.width = WIDTH;
        frame.height = HEIGHT;
        frame.pixel_format = pfnc::BayerRG8;
        frame.status = FrameStatus::complete;
        return frame;
    }
}

TEST(Calibration, fits_the_gains_that_undo_a_tint_over_its_frames)
{
    std::vector<uint8_t> pixels = chart({1.4, 1.0, 0.7});
    Frame const frame = bayer(pixels);
    Calibration calibration;
    EXPECT_FALSE(calibration.running());
    calibration.start(processing::Settings{});
    for (int i = 1; i < Calibration::FRAMES; ++i)
    {
        EXPECT_FALSE(calibration.add(frame)) << i;
        EXPECT_TRUE(calibration.running());
    }
    ASSERT_TRUE(calibration.corners());
    ASSERT_TRUE(calibration.add(frame)) << calibration.status();
    EXPECT_FALSE(calibration.running());
    processing::ColorFit const& fitted = *calibration.fitted();
    EXPECT_NEAR(fitted.gains[0], 1.0 / 1.4, 0.03);
    EXPECT_FLOAT_EQ(fitted.gains[1], 1.0f);
    EXPECT_NEAR(fitted.gains[2], 1.0 / 0.7, 0.05);
    EXPECT_LT(fitted.after.mean, fitted.before.mean + 0.5);
    EXPECT_TRUE(calibration.status().starts_with("colour error ")) << calibration.status();
}

TEST(Calibration, stops_when_no_chart_shows)
{
    std::vector<uint8_t> pixels(std::size_t{WIDTH} * HEIGHT, 90);
    Frame const frame = bayer(pixels);
    Calibration calibration;
    calibration.start(processing::Settings{});
    for (int i = 0; i < Calibration::FRAMES; ++i)
    {
        EXPECT_FALSE(calibration.add(frame));
    }
    EXPECT_FALSE(calibration.running());
    EXPECT_FALSE(calibration.fitted());
    EXPECT_TRUE(calibration.status().starts_with("no chart found")) << calibration.status();
}

TEST(CalibrationFile, round_trips_the_colour_through_a_parameter_file)
{
    processing::Settings fitted;
    fitted.gains = {0.7142857f, 1.0f, 1.4285715f};
    fitted.matrix = {1.6f, -0.4f, -0.2f, -0.3f, 1.5f, -0.2f, -0.1f, -0.5f, 1.6f};
    fitted.black_offsets = {0.05f, 0.025f, 0.0375f};
    std::vector<Setting> file{{"Width", "640"}};
    std::vector<Setting> const colour = colour_settings(fitted);
    ASSERT_EQ(colour.size(), 3u);
    EXPECT_EQ(colour[0].feature, "KickCam.Gains");
    file.insert(file.end(), colour.begin(), colour.end());

    auto parsed = parse_settings(format_settings(file));
    ASSERT_TRUE(parsed);
    processing::Settings loaded;
    ASSERT_TRUE(take_colour(*parsed, loaded));
    EXPECT_EQ(*parsed, (std::vector<Setting>{{"Width", "640"}}));
    EXPECT_EQ(loaded.gains, fitted.gains);
    EXPECT_EQ(loaded.matrix, fitted.matrix);
    EXPECT_EQ(loaded.black_offsets, fitted.black_offsets);
}

TEST(CalibrationFile, a_neutral_file_removes_a_calibration)
{
    std::vector<Setting> neutral = colour_settings(processing::Settings{});
    ASSERT_EQ(neutral.size(), 3u);
    auto parsed = parse_settings(format_settings(neutral));
    ASSERT_TRUE(parsed);
    processing::Settings tinted;
    tinted.gains = {2.0f, 1.0f, 0.5f};
    tinted.matrix = {1.6f, -0.4f, -0.2f, -0.3f, 1.5f, -0.2f, -0.1f, -0.5f, 1.6f};
    tinted.black_offsets = {0.01f, 0.02f, 0.03f};
    ASSERT_TRUE(take_colour(*parsed, tinted));
    EXPECT_TRUE(parsed->empty());
    EXPECT_EQ(tinted.gains, (std::array{1.0f, 1.0f, 1.0f}));
    EXPECT_EQ(tinted.matrix, processing::IDENTITY);
    EXPECT_EQ(tinted.black_offsets, (std::array{0.0f, 0.0f, 0.0f}));
}

TEST(CalibrationFile, a_camera_only_file_keeps_the_calibration)
{
    std::vector<Setting> settings{{"Width", "640"}};
    processing::Settings tinted;
    tinted.gains = {2.0f, 1.0f, 0.5f};
    ASSERT_TRUE(take_colour(settings, tinted));
    EXPECT_EQ(tinted.gains, (std::array{2.0f, 1.0f, 0.5f}));
}

TEST(CalibrationFile, a_bad_colour_line_changes_nothing)
{
    for (Setting const& wrong : {Setting{"KickCam.Gains", "1 1"}, Setting{"KickCam.Gains", "1 1 300"}, Setting{"KickCam.Gains", "1 -1 1"},
                                 Setting{"KickCam.Matrix", "1 0 0 0 1 0 0 0 9"}, Setting{"KickCam.Matrix", "1 0 0 0 1 0 0 0 1 x"},
                                 Setting{"KickCam.BlackOffsets", "0 -0.1 0"}, Setting{"KickCam.BlackOffsets", "0 1 0"},
                                 Setting{"KickCam.BlackOffsets", "0 0.25 0"}, Setting{"KickCam.Curve", "srgb"}})
    {
        std::vector<Setting> settings{{"Width", "640"}, wrong};
        processing::Settings colour;
        colour.gains = {2.0f, 1.0f, 0.5f};
        auto taken = take_colour(settings, colour);
        ASSERT_FALSE(taken) << wrong.value;
        EXPECT_EQ(taken.error(), Errc::invalid_value);
        EXPECT_TRUE(taken.error().detail.starts_with(wrong.feature)) << taken.error().detail;
        EXPECT_EQ(settings.size(), 2u);
        EXPECT_EQ(settings[0].feature, "Width");
        EXPECT_EQ(colour.gains, (std::array{2.0f, 1.0f, 0.5f}));
    }
}

TEST(Calibration, look_finds_and_measures_the_chart_apart_from_the_fit)
{
    std::vector<uint8_t> pixels = chart({1.0, 1.0, 1.0});
    Calibration calibration;
    auto seen = calibration.look(bayer(pixels), processing::Settings{});
    ASSERT_TRUE(seen) << seen.error().message();
    EXPECT_EQ(seen->width, WIDTH);
    EXPECT_EQ(seen->height, HEIGHT);
    EXPECT_LT(seen->corners[0].x, seen->corners[1].x);
    EXPECT_GT(seen->patches.pixels[0], 0u);
    EXPECT_FALSE(calibration.running());
    EXPECT_EQ(calibration.measured(), 0);

    std::vector<uint8_t> plain(std::size_t{WIDTH} * HEIGHT, 90);
    auto missing = calibration.look(bayer(plain), processing::Settings{});
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error(), Errc::not_available);
}
