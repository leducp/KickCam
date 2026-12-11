#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include "kickcam/processing/Settings.h"
#include "kickcam/processing/Statistics.h"
#include "kickcam/processing/Step.h"

using namespace kickcam;
using namespace kickcam::processing;

namespace
{
    constexpr double TARGET = 110.0 / 255.0;
    constexpr Step EXPOSURE{.rate = 1.0, .max_factor = 4.0, .tolerance = 0.05};

    Statistics exposed(double exposure)
    {
        Statistics statistics;
        statistics.range = 1000;
        statistics.bin_cells[0] = 100;
        statistics.bin_sums[0] = static_cast<uint64_t>(std::min(exposure, 1000.0)) * statistics.bin_cells[0];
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

    double exposure_step(double exposure, double min, double max)
    {
        return step(exposure, TARGET / *mean_level(exposed(exposure)), min, max, EXPOSURE);
    }
}

TEST(Step, exposure_converges_from_dark_and_saturated_frames)
{
    for (double exposure : {1.0, 3000.0})
    {
        for (int i = 0; i < 10; ++i)
        {
            exposure = exposure_step(exposure, 1.0, 100000.0);
        }
        EXPECT_NEAR(*mean_level(exposed(exposure)), TARGET, 0.05 * TARGET) << exposure;
    }
}

TEST(Step, a_step_is_bounded_by_the_max_factor)
{
    EXPECT_DOUBLE_EQ(step(100.0, 10.0, 1.0, 1e6, EXPOSURE), 400.0);
    EXPECT_DOUBLE_EQ(step(100.0, 0.1, 1.0, 1e6, EXPOSURE), 25.0);
    EXPECT_DOUBLE_EQ(step(100.0, 0.0, 1.0, 1e6, EXPOSURE), 25.0);
    EXPECT_DOUBLE_EQ(step(100.0, 2.0, 1.0, 1e6, EXPOSURE), 200.0);
}

TEST(Step, a_black_frame_steps_up_without_dividing_by_zero)
{
    double const correction = TARGET / *mean_level(exposed(0.0));
    EXPECT_TRUE(std::isinf(correction));
    EXPECT_DOUBLE_EQ(step(100.0, correction, 1.0, 1e6, EXPOSURE), 400.0);
    EXPECT_FALSE(mean_level(Statistics{}));
}

TEST(Step, the_value_stays_within_its_range)
{
    EXPECT_DOUBLE_EQ(step(900.0, 4.0, 1.0, 1000.0, EXPOSURE), 1000.0);
    EXPECT_DOUBLE_EQ(step(1000.0, 2.0, 1.0, 1000.0, EXPOSURE), 1000.0);
    EXPECT_DOUBLE_EQ(step(2.0, 0.1, 1.0, 1000.0, EXPOSURE), 1.0);
    EXPECT_DOUBLE_EQ(step(5000.0, 1.2, 1.0, 1000.0, EXPOSURE), 1000.0);
}

TEST(Step, a_value_at_zero_moves)
{
    EXPECT_DOUBLE_EQ(step(0.0, 2.0, 0.0, 10000.0, EXPOSURE), 2.0);
    EXPECT_DOUBLE_EQ(step(0.0, 0.5, 0.0, 10000.0, EXPOSURE), 0.5);
}

TEST(Step, a_correction_within_the_tolerance_leaves_the_value)
{
    EXPECT_DOUBLE_EQ(step(100.0, 1.04, 1.0, 1e6, EXPOSURE), 100.0);
    EXPECT_DOUBLE_EQ(step(100.0, 0.96, 1.0, 1e6, EXPOSURE), 100.0);
    EXPECT_DOUBLE_EQ(step(100.0, 1.06, 1.0, 1e6, EXPOSURE), 106.0);
    EXPECT_DOUBLE_EQ(step(100.0, 1.001, 1.0, 1e6, Step{.tolerance = 0.0}), 100.1);
}

TEST(Step, the_rate_converges_on_a_control_that_acts_quadratically)
{
    // The GE134GC's measured colour correction is the square of the required gain change.
    Step const half{.rate = 0.5, .max_factor = 1.25, .tolerance = 0.02};
    double gain = 1.0;
    for (int i = 0; i < 20; ++i)
    {
        double const red = 4.0 * gain * gain;
        gain = step(gain, 1.0 / red, 0.1, 10.0, half);
    }
    EXPECT_NEAR(gain, 0.5, 0.01);

    gain = 0.4;
    for (int i = 0; i < 20; ++i)
    {
        double const red = 4.0 * gain * gain;
        gain = step(gain, 1.0 / red, 0.1, 10.0, Step{.rate = 1.0, .max_factor = 10.0, .tolerance = 0.02});
    }
    EXPECT_GT(std::abs(gain - 0.5), 0.05);
}

TEST(Step, software_gains_converge_on_grey_world)
{
    // The statistics of the raw frame: the converter's gains do not show in them.
    auto const wanted = *grey_world(coloured(200, 400, 800));
    Step const smooth{.rate = 0.5, .max_factor = 2.0, .tolerance = 0.01};
    std::array<float, 3> gains{1.0f, 1.0f, 1.0f};
    for (int i = 0; i < 10; ++i)
    {
        for (std::size_t c = 0; c < gains.size(); ++c)
        {
            gains[c] = static_cast<float>(step(gains[c], wanted[c] / gains[c], 0.0, MAX_GAIN, smooth));
        }
    }
    EXPECT_NEAR(gains[0], 2.0f, 0.03f);
    EXPECT_FLOAT_EQ(gains[1], 1.0f);
    EXPECT_NEAR(gains[2], 0.5f, 0.01f);
}

TEST(Step, a_saturated_frame_steps_down)
{
    double const correction = TARGET / *mean_level(exposed(std::numeric_limits<double>::max()));
    EXPECT_DOUBLE_EQ(correction, TARGET);
    EXPECT_DOUBLE_EQ(step(1000.0, correction, 1.0, 1e6, EXPOSURE), 1000.0 * TARGET);
}

TEST(Step, a_nan_correction_leaves_the_value)
{
    EXPECT_DOUBLE_EQ(step(100.0, std::numeric_limits<double>::quiet_NaN(), 1.0, 1e6, EXPOSURE), 100.0);
}

TEST(Damping, a_reversal_halves_the_rate_and_only_a_larger_error_restores_it)
{
    Step const policy{.rate = 0.5, .max_factor = 4.0, .tolerance = 0.02};
    Damping damping;
    EXPECT_EQ(damping.apply(policy, 2.0).rate, 0.5);
    EXPECT_EQ(damping.apply(policy, 0.5).rate, 0.25);
    EXPECT_EQ(damping.apply(policy, 2.0).rate, 0.125);
    EXPECT_EQ(damping.apply(policy, 2.0).rate, 0.125); // no larger than at the reversal: held
    EXPECT_EQ(damping.apply(policy, 4.0).rate, 0.25);  // twice the error: the scene changed
    EXPECT_EQ(damping.apply(policy, 4.0).rate, 0.5);
    EXPECT_EQ(damping.apply(policy, 4.0).rate, 0.5);
    for (int i = 0; i < 10; ++i)
    {
        damping.apply(policy, 2.0 - 1.5 * (i % 2));
    }
    EXPECT_EQ(damping.apply(policy, 2.0).rate, 0.5 / 16.0); // the floor
    EXPECT_EQ(damping.apply(policy, 1.01).rate, 0.5);        // settled: the reversal is forgotten
    EXPECT_EQ(damping.apply(policy, 0.5).rate, 0.5 / 16.0);
    EXPECT_EQ(damping.apply(policy, 0.5).rate, 0.5 / 8.0);
}

// The GE134GC's blue gain at Gamma 201: 60 reads 2.3% short and 61 3% over, so no integer is within tolerance.
TEST(Damping, an_integer_control_stops_between_two_increments)
{
    Step const policy{.rate = 0.5, .max_factor = 1.25, .tolerance = 0.02};
    Damping damping;
    double gain = 57.0;
    int moves = 0;
    for (int i = 0; i < 60; ++i)
    {
        double const correction = std::pow(60.4 / gain, 4.0);
        double const next = std::round(step(gain, correction, 0.0, 400.0, damping.apply(policy, correction)));
        if (i >= 20 and next != gain)
        {
            ++moves;
        }
        gain = next;
    }
    EXPECT_TRUE(gain == 60.0 or gain == 61.0) << gain;
    EXPECT_EQ(moves, 0);
}

// The GE134GC with Gamma 201: its blue gain changes the measured blue as the gain to the fourth.
TEST(Damping, a_fourth_power_response_settles_where_the_undamped_step_oscillates)
{
    Step const policy{.rate = 0.5, .max_factor = 1.25, .tolerance = 0.02};
    auto run = [&](bool damped)
    {
        Damping damping;
        double gain = 57.0;
        for (int i = 0; i < 40; ++i)
        {
            double const correction = std::pow(61.0 / gain, 4.0);
            Step used = policy;
            if (damped)
            {
                used = damping.apply(policy, correction);
            }
            gain = step(gain, correction, 0.0, 400.0, used);
        }
        return gain;
    };
    EXPECT_NEAR(run(true), 61.0, 61.0 * 0.005);
    EXPECT_GT(std::abs(run(false) - 61.0), 61.0 * 0.05);
}
