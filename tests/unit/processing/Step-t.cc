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

    // A scene whose level grows linearly with the exposure up to saturation.
    Statistics exposed(double exposure)
    {
        Statistics statistics;
        statistics.range = 1000;
        statistics.sampled = 100;
        statistics.level = static_cast<uint64_t>(std::min(exposure, 1000.0)) * statistics.sampled;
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
    // A value outside the range, as a camera reports after its range moved.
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
    // The measured correction is the square of the one the gain needs, as the GE134GC's colour gains do.
    Step const half{.rate = 0.5, .max_factor = 1.25, .tolerance = 0.02};
    double gain = 1.0;
    for (int i = 0; i < 20; ++i)
    {
        double const red = 4.0 * gain * gain;
        gain = step(gain, 1.0 / red, 0.1, 10.0, half);
    }
    EXPECT_NEAR(gain, 0.5, 0.01);

    // A full step overshoots it every time.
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
