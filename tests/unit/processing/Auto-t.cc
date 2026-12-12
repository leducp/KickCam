#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <utility>

#include "kickcam/processing/Auto.h"

using namespace kickcam;
using namespace kickcam::processing;

namespace
{
    constexpr Exposure MIN{10.0, 1.0};
    constexpr Exposure MAX{10000.0, 16.0};

    double level_of(Exposure const& exposure, double scene)
    {
        return std::min(1.0, scene * exposure.time * exposure.gain);
    }

    // Samples spread evenly over [low, high), as fractions of the range.
    Statistics spread(double low, double high)
    {
        Statistics statistics;
        statistics.range = 1000;
        for (std::size_t bin = 0; bin < BINS; ++bin)
        {
            double const centre = (static_cast<double>(bin) + 0.5) / BINS;
            if (centre >= low and centre < high)
            {
                statistics.bin_cells[bin] = 100;
                statistics.bin_sums[bin] = static_cast<uint64_t>(100.0 * centre * statistics.range);
            }
        }
        return statistics;
    }

    Statistics coloured(uint64_t red, uint64_t green, uint64_t blue)
    {
        Statistics statistics;
        statistics.range = 1000;
        statistics.sums[0] = {red, green, blue};
        statistics.cells[0] = 1;
        return statistics;
    }
}

TEST(AutoExposure, raises_the_time_before_the_gain)
{
    AutoExposure const automatic;
    double const target = automatic.target;
    EXPECT_EQ(automatic.next(target / 2.0, {1000.0, 1.0}, MIN, MAX), (Exposure{2000.0, 1.0}));
    EXPECT_EQ(automatic.next(target / 2.0, {10000.0, 1.0}, MIN, MAX), (Exposure{10000.0, 2.0}));
    EXPECT_EQ(automatic.next(target / 2.0, {9990.0, 1.0}, MIN, MAX), (Exposure{9990.0, 2.0}));
    EXPECT_EQ(automatic.next(target / 2.0, {10000.0, 16.0}, MIN, MAX), (Exposure{10000.0, 16.0}));
}

TEST(AutoExposure, lowers_the_gain_before_the_time)
{
    AutoExposure const automatic;
    double const target = automatic.target;
    EXPECT_EQ(automatic.next(2.0 * target, {10000.0, 4.0}, MIN, MAX), (Exposure{10000.0, 2.0}));
    EXPECT_EQ(automatic.next(2.0 * target, {10000.0, 1.0}, MIN, MAX), (Exposure{5000.0, 1.0}));
    EXPECT_EQ(automatic.next(2.0 * target, {10.0, 1.0}, MIN, MAX), (Exposure{10.0, 1.0}));
}

TEST(AutoExposure, a_zero_minimum_gain_is_reached)
{
    AutoExposure const automatic;
    Exposure const min{10.0, 0.0};
    Exposure const max{10000.0, 24.0};
    double const target = automatic.target;
    EXPECT_EQ(automatic.next(2.0 * target, {10000.0, 4.0}, min, max), (Exposure{10000.0, 2.0}));
    EXPECT_EQ(automatic.next(2.0 * target, {10000.0, 2.0}, min, max), (Exposure{10000.0, 0.0}));
    EXPECT_EQ(automatic.next(2.0 * target, {10000.0, 0.0}, min, max), (Exposure{5000.0, 0.0}));
}

TEST(AutoExposure, a_positive_minimum_gain_is_not_snapped_to)
{
    AutoExposure const automatic;
    EXPECT_EQ(automatic.next(2.0 * automatic.target, {10000.0, 3.0}, MIN, MAX), (Exposure{10000.0, 1.5}));
    EXPECT_EQ(automatic.next(8.0 * automatic.target, {10000.0, 3.0}, MIN, MAX), (Exposure{10000.0, 1.0}));
}

TEST(AutoExposure, converges_in_order_both_ways)
{
    for (auto [scene, start] : {std::pair{1e-5, Exposure{100.0, 1.0}}, std::pair{1e-2, Exposure{100.0, 4.0}}})
    {
        AutoExposure const automatic;
        Exposure exposure = start;
        for (int i = 0; i < 30; ++i)
        {
            Exposure const next = automatic.next(level_of(exposure, scene), exposure, MIN, MAX);
            if (next.gain > exposure.gain)
            {
                EXPECT_GE(exposure.time * (1.0 + automatic.step.tolerance), MAX.time) << i;
            }
            if (next.time < exposure.time)
            {
                EXPECT_EQ(exposure.gain, MIN.gain) << i;
            }
            exposure = next;
        }
        EXPECT_NEAR(level_of(exposure, scene), automatic.target, automatic.step.tolerance * automatic.target) << scene;
    }
}

TEST(Settling, skips_frames_after_a_start)
{
    Settling settling;
    settling.frames = 2;
    EXPECT_TRUE(settling.measure_frame());
    settling.start();
    EXPECT_FALSE(settling.measure_frame());
    EXPECT_FALSE(settling.measure_frame());
    EXPECT_TRUE(settling.measure_frame());
    EXPECT_TRUE(settling.measure_frame());
}

TEST(AutoExposure, holds_the_bounds)
{
    AutoExposure const automatic;
    double const target = automatic.target;
    Exposure const ceiling{5000.0, 4.0};
    EXPECT_EQ(automatic.next(target, {8000.0, 8.0}, MIN, ceiling), (Exposure{5000.0, 4.0}));
    EXPECT_EQ(automatic.next(target / 4.0, {4000.0, 1.0}, MIN, ceiling), (Exposure{5000.0, 1.0}));
    EXPECT_EQ(automatic.next(target / 8.0, {5000.0, 2.0}, MIN, ceiling), (Exposure{5000.0, 4.0}));
    EXPECT_EQ(automatic.next(target * 8.0, {20.0, 1.0}, MIN, ceiling), (Exposure{10.0, 1.0}));
}

TEST(AutoExposure, a_black_frame_steps_up_and_nan_leaves_the_exposure)
{
    AutoExposure const automatic;
    EXPECT_EQ(automatic.next(0.0, {1000.0, 1.0}, MIN, MAX), (Exposure{4000.0, 1.0}));
    double const nan = std::numeric_limits<double>::quiet_NaN();
    EXPECT_EQ(automatic.next(nan, {1000.0, 1.0}, MIN, MAX), (Exposure{1000.0, 1.0}));
}

TEST(AutoWhiteBalance, software_gains_converge)
{
    AutoWhiteBalance const automatic;
    Statistics const raw = coloured(200, 400, 800);
    std::array<float, 3> gains{1.0f, 1.0f, 1.0f};
    for (int i = 0; i < 20; ++i)
    {
        auto factors = grey_world(raw, gains, automatic.zones);
        ASSERT_TRUE(factors);
        for (std::size_t c = 0; c < gains.size(); ++c)
        {
            gains[c] = static_cast<float>(step(gains[c], (*factors)[c], 0.0, 16.0, automatic.step));
        }
    }
    EXPECT_NEAR(gains[0], 2.0f, 0.05f);
    EXPECT_FLOAT_EQ(gains[1], 1.0f);
    EXPECT_NEAR(gains[2], 0.5f, 0.02f);
}

TEST(AutoTone, stretches_between_the_darkest_and_brightest_samples)
{
    AutoTone automatic;
    automatic.smoothing = 1.0;
    Tone const tone = *automatic.next(spread(0.05, 0.7), Tone{});
    EXPECT_NEAR(tone.black, 0.05, 0.01);
    EXPECT_NEAR(tone.white, 0.7, 0.02);
    EXPECT_FLOAT_EQ(tone.gamma, 1.0f); // the log average is past mid-grey: no lift
}

TEST(AutoTone, lifts_the_mid_tones_of_a_dark_frame)
{
    AutoTone automatic;
    automatic.smoothing = 1.0;
    Tone const tone = *automatic.next(spread(0.0, 0.1), Tone{});
    EXPECT_NEAR(tone.black, 0.0, 0.001);
    EXPECT_FLOAT_EQ(tone.white, automatic.white_min);
    // Log average 0.036, 0.072 of the way to white: a gamma of 1.53 brings it to 0.18.
    EXPECT_NEAR(tone.gamma, 1.53, 0.02);
}

// A macro scene: a white card over a third of the frame beside a darker subject. The mean would darken the subject.
TEST(AutoTone, a_large_bright_area_barely_darkens_the_rest)
{
    Statistics statistics = spread(0.03, 0.35);
    Statistics const card = spread(0.85, 0.9);
    for (std::size_t bin = 0; bin < BINS; ++bin)
    {
        statistics.bin_cells[bin] += 4 * card.bin_cells[bin];
        statistics.bin_sums[bin] += 4 * card.bin_sums[bin];
    }
    Tone const tone = *AutoTone{.smoothing = 1.0}.next(statistics, Tone{});
    EXPECT_FLOAT_EQ(tone.gamma, 1.0f);
}

TEST(AutoTone, holds_its_limits)
{
    AutoTone automatic;
    automatic.smoothing = 1.0;
    Tone const bright = *automatic.next(spread(0.4, 1.0), Tone{});
    EXPECT_FLOAT_EQ(bright.black, automatic.black_max);
    EXPECT_NEAR(bright.white, 1.0, 0.01);
    EXPECT_FLOAT_EQ(bright.gamma, 1.0f);

    Tone const dark = *automatic.next(spread(0.0, 0.02), Tone{});
    EXPECT_NEAR(dark.black, 0.0, 0.01);
    EXPECT_FLOAT_EQ(dark.white, automatic.white_min);
    EXPECT_FLOAT_EQ(dark.gamma, GAMMA_MAX);
}

TEST(AutoTone, moves_part_way_per_frame_and_needs_samples)
{
    AutoTone automatic;
    Tone const target = *AutoTone{.smoothing = 1.0}.next(spread(0.0, 0.1), Tone{});
    Tone const first = *automatic.next(spread(0.0, 0.1), Tone{});
    EXPECT_NEAR(first.black, 0.25 * target.black, 1e-6);
    EXPECT_NEAR(first.white, 1.0 - 0.25 * (1.0 - target.white), 1e-6);
    EXPECT_GT(first.gamma, 1.0f);
    EXPECT_LT(first.gamma, target.gamma);
    Tone tone = first;
    for (int i = 0; i < 60; ++i)
    {
        tone = *automatic.next(spread(0.0, 0.1), tone);
    }
    EXPECT_NEAR(tone.gamma, target.gamma, 1e-4);
    EXPECT_EQ(automatic.next(Statistics{}, Tone{}).error(), Errc::out_of_range);
}
