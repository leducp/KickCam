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

    AutoExposure immediate()
    {
        AutoExposure automatic;
        automatic.settle_frames = 0;
        return automatic;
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
    AutoExposure automatic = immediate();
    double const target = automatic.target;
    EXPECT_EQ(automatic.update(target / 2.0, {1000.0, 1.0}, MIN, MAX), (Exposure{2000.0, 1.0}));
    EXPECT_EQ(automatic.update(target / 2.0, {10000.0, 1.0}, MIN, MAX), (Exposure{10000.0, 2.0}));
    EXPECT_EQ(automatic.update(target / 2.0, {9990.0, 1.0}, MIN, MAX), (Exposure{9990.0, 2.0}));
    EXPECT_EQ(automatic.update(target / 2.0, {10000.0, 16.0}, MIN, MAX), (Exposure{10000.0, 16.0}));
}

TEST(AutoExposure, lowers_the_gain_before_the_time)
{
    AutoExposure automatic = immediate();
    double const target = automatic.target;
    EXPECT_EQ(automatic.update(2.0 * target, {10000.0, 4.0}, MIN, MAX), (Exposure{10000.0, 2.0}));
    EXPECT_EQ(automatic.update(2.0 * target, {10000.0, 1.0}, MIN, MAX), (Exposure{5000.0, 1.0}));
    EXPECT_EQ(automatic.update(2.0 * target, {10.0, 1.0}, MIN, MAX), (Exposure{10.0, 1.0}));
}

TEST(AutoExposure, a_gain_in_db_reaches_its_minimum)
{
    AutoExposure automatic = immediate();
    Exposure const min{10.0, 0.0};
    Exposure const max{10000.0, 24.0};
    double const target = automatic.target;
    EXPECT_EQ(automatic.update(2.0 * target, {10000.0, 4.0}, min, max), (Exposure{10000.0, 2.0}));
    EXPECT_EQ(automatic.update(2.0 * target, {10000.0, 2.0}, min, max), (Exposure{10000.0, 0.0}));
    EXPECT_EQ(automatic.update(2.0 * target, {10000.0, 0.0}, min, max), (Exposure{5000.0, 0.0}));
}

TEST(AutoExposure, converges_in_order_both_ways)
{
    for (auto [scene, start] : {std::pair{1e-5, Exposure{100.0, 1.0}}, std::pair{1e-2, Exposure{100.0, 4.0}}})
    {
        AutoExposure automatic = immediate();
        Exposure exposure = start;
        for (int i = 0; i < 30; ++i)
        {
            Exposure const next = automatic.update(level_of(exposure, scene), exposure, MIN, MAX);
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

TEST(AutoExposure, settles_for_frames_after_a_change)
{
    AutoExposure automatic;
    automatic.settle_frames = 2;
    double const target = automatic.target;
    EXPECT_TRUE(automatic.measure_frame());
    EXPECT_EQ(automatic.update(target, {1000.0, 1.0}, MIN, MAX), (Exposure{1000.0, 1.0}));
    EXPECT_TRUE(automatic.measure_frame());
    EXPECT_EQ(automatic.update(target / 2.0, {1000.0, 1.0}, MIN, MAX), (Exposure{2000.0, 1.0}));
    EXPECT_FALSE(automatic.measure_frame());
    EXPECT_FALSE(automatic.measure_frame());
    EXPECT_TRUE(automatic.measure_frame());
    EXPECT_TRUE(automatic.measure_frame());
}

TEST(AutoExposure, holds_the_bounds)
{
    AutoExposure automatic = immediate();
    double const target = automatic.target;
    Exposure const ceiling{5000.0, 4.0};
    EXPECT_EQ(automatic.update(target, {8000.0, 8.0}, MIN, ceiling), (Exposure{5000.0, 4.0}));
    EXPECT_EQ(automatic.update(target / 4.0, {4000.0, 1.0}, MIN, ceiling), (Exposure{5000.0, 1.0}));
    EXPECT_EQ(automatic.update(target / 8.0, {5000.0, 2.0}, MIN, ceiling), (Exposure{5000.0, 4.0}));
    EXPECT_EQ(automatic.update(target * 8.0, {20.0, 1.0}, MIN, ceiling), (Exposure{10.0, 1.0}));
}

TEST(AutoExposure, a_black_frame_steps_up_and_nan_leaves_the_exposure)
{
    AutoExposure automatic = immediate();
    EXPECT_EQ(automatic.update(0.0, {1000.0, 1.0}, MIN, MAX), (Exposure{4000.0, 1.0}));
    double const nan = std::numeric_limits<double>::quiet_NaN();
    EXPECT_EQ(automatic.update(nan, {1000.0, 1.0}, MIN, MAX), (Exposure{1000.0, 1.0}));
}

TEST(AutoWhiteBalance, gives_the_grey_world_factors_and_settles_on_a_change)
{
    AutoWhiteBalance automatic;
    automatic.settle_frames = 1;
    std::array<float, 3> const one{1.0f, 1.0f, 1.0f};
    EXPECT_EQ(automatic.update(coloured(101, 100, 99), one), *grey_world(coloured(101, 100, 99), one));
    EXPECT_TRUE(automatic.measure_frame());

    EXPECT_EQ(automatic.update(coloured(200, 100, 50), one), (std::array<float, 3>{0.5f, 1.0f, 2.0f}));
    EXPECT_FALSE(automatic.measure_frame());
    EXPECT_TRUE(automatic.measure_frame());

    EXPECT_EQ(automatic.update(Statistics{}, one).error(), Errc::out_of_range);
    EXPECT_TRUE(automatic.measure_frame());
}

TEST(AutoWhiteBalance, refuses_a_gain_no_factor_can_correct)
{
    AutoWhiteBalance automatic;
    automatic.settle_frames = 1;
    for (std::array<float, 3> const gains : {std::array{0.0f, 1.0f, 1.0f}, std::array{1.0f, 0.0f, 1.0f}, std::array{1.0f, 1.0f, 0.0f}})
    {
        EXPECT_EQ(automatic.update(coloured(200, 100, 50), gains).error(), Errc::out_of_range);
        EXPECT_TRUE(automatic.measure_frame());
    }
}

TEST(AutoWhiteBalance, software_gains_converge)
{
    AutoWhiteBalance automatic;
    automatic.settle_frames = 0;
    Statistics const raw = coloured(200, 400, 800);
    std::array<float, 3> gains{1.0f, 1.0f, 1.0f};
    for (int i = 0; i < 20; ++i)
    {
        auto factors = automatic.update(raw, gains);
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
