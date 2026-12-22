#include <gtest/gtest.h>

#include <cmath>
#include <vector>

#include "Checks.h"

using namespace kickcam;
using namespace kickcam::ui;

namespace
{
    constexpr uint32_t WIDTH = 640;
    constexpr uint32_t HEIGHT = 480;
    constexpr uint64_t PIXELS = 100;

    double linear(double code)
    {
        double const unit = code / 255.0;
        if (unit <= 0.04045)
        {
            return unit / 12.92;
        }
        return std::pow((unit + 0.055) / 1.055, 2.4);
    }

    double code(double linear_value)
    {
        return 255.0 * (1.055 * std::pow(linear_value, 1.0 / 2.4) - 0.055);
    }

    // The chart as an exposure of the references, codes rounded.
    processing::Patches patches(double exposure)
    {
        processing::Patches seen;
        for (std::size_t patch = 0; patch < processing::PATCHES; ++patch)
        {
            for (std::size_t c = 0; c < 3; ++c)
            {
                double const value = std::round(code(exposure * linear(processing::CHECKER_SRGB[patch][c])));
                seen.sums[patch][c] = static_cast<uint64_t>(value) * PIXELS;
            }
            seen.pixels[patch] = PIXELS;
        }
        return seen;
    }

    // Upright, 200 pixels between dark skin and bluish green.
    constexpr processing::Corners UPRIGHT{{{100.0, 100.0}, {300.0, 100.0}, {300.0, 220.0}, {100.0, 220.0}}};

    result<Sighting> sighting(processing::Corners const& corners, processing::Patches const& seen)
    {
        return Sighting{corners, seen, WIDTH, HEIGHT};
    }

    void set(processing::Patches& seen, std::size_t patch, double codes)
    {
        for (uint64_t& sum : seen.sums[patch])
        {
            sum = static_cast<uint64_t>(codes) * PIXELS;
        }
    }
}

TEST(CameraChecks, a_feature_off_its_neutral_value_needs_a_fix)
{
    std::vector<FeatureText> const features{
        {"Gamma", "0.45", true},
        {"Contrast", "0", true},
        {"ExposureAuto", "Continuous", false},
        {"GainAuto", "Continuous", true},
        {"BalanceWhiteAuto", "Off", true},
    };
    std::vector<CameraCheck> const checks = camera_checks(features);
    ASSERT_EQ(checks.size(), PREPARED.size());
    EXPECT_EQ(checks[0].feature, "Gamma");
    EXPECT_EQ(checks[0].state, State::warn);
    EXPECT_EQ(checks[0].fix, "1");
    EXPECT_TRUE(checks[0].detail.starts_with("Gamma is 0.45.")) << checks[0].detail;
    EXPECT_EQ(checks[1].state, State::manual);
    EXPECT_EQ(checks[2].state, State::warn);
    EXPECT_FALSE(checks[2].writable);
    EXPECT_TRUE(checks[2].detail.ends_with("change it now.")) << checks[2].detail;
    EXPECT_EQ(checks[3].feature, "GainAuto");
    EXPECT_EQ(checks[3].state, State::warn);
    EXPECT_TRUE(checks[3].writable);
    EXPECT_EQ(checks[3].fix, "Off");
    EXPECT_EQ(checks[4].state, State::ok);
    EXPECT_EQ(checks[5].feature, "Sharpness");
    EXPECT_EQ(checks[5].state, State::absent);
}

TEST(CameraChecks, numbers_compare_by_value_and_unreadable_counts_as_absent)
{
    std::vector<FeatureText> const features{{"Gamma", "1.000", true}, {"Contrast", std::nullopt, true}};
    std::vector<CameraCheck> const checks = camera_checks(features);
    EXPECT_EQ(checks[0].state, State::ok);
    EXPECT_EQ(checks[1].state, State::absent);
}

TEST(CameraChecks, a_vendor_integer_gamma_is_checked_by_hand)
{
    for (char const* value : {"1", "100"})
    {
        std::vector<FeatureText> const features{{"Gamma", value, true, true}};
        CameraCheck const check = camera_checks(features)[0];
        EXPECT_EQ(check.state, State::manual) << value;
        EXPECT_TRUE(check.fix.empty());
        EXPECT_TRUE(check.detail.ends_with("Check it by hand.")) << check.detail;
        EXPECT_TRUE(check.hand.contains("vendor integer")) << check.hand;
    }
}

TEST(CameraChecks, a_float_gamma_is_fixed_to_linear)
{
    std::vector<FeatureText> const features{{"Gamma", "2.2", true, false}};
    CameraCheck const check = camera_checks(features)[0];
    EXPECT_EQ(check.state, State::warn);
    EXPECT_EQ(check.fix, "1");
    EXPECT_EQ(camera_checks(std::vector<FeatureText>{{"Gamma", "1.0", true, false}})[0].state, State::ok);
}

TEST(CameraChecks, contrast_and_sharpness_are_never_fixed)
{
    for (bool integer : {false, true})
    {
        std::vector<FeatureText> const features{{"Contrast", "0", true, integer}, {"Sharpness", "3", true, integer}};
        std::vector<CameraCheck> const checks = camera_checks(features);
        for (std::size_t i : {std::size_t{1}, std::size_t{5}})
        {
            EXPECT_EQ(checks[i].state, State::manual) << checks[i].feature;
            EXPECT_TRUE(checks[i].fix.empty());
        }
    }
}

TEST(FramingChecks, a_missing_chart_blocks_and_the_rest_waits)
{
    std::array<Check, 5> const checks = framing_checks(make_unexpected(Errc::not_available));
    EXPECT_EQ(checks[0].state, State::bad);
    for (std::size_t i = 1; i < checks.size(); ++i)
    {
        EXPECT_EQ(checks[i].state, State::wait) << i;
    }
    EXPECT_TRUE(blocks(checks));
    EXPECT_FALSE(blocks(waiting_checks()));
}

TEST(FramingChecks, an_upright_evenly_lit_chart_passes)
{
    std::array<Check, 5> const checks = framing_checks(sighting(UPRIGHT, patches(0.8)));
    for (Check const& check : checks)
    {
        EXPECT_EQ(check.state, State::ok) << check.label << ": " << check.detail;
    }
    EXPECT_EQ(checks[2].detail, "41% of the image width.");
    EXPECT_FALSE(blocks(checks));
    EXPECT_FALSE(warns(checks));
}

TEST(FramingChecks, upside_down_or_on_its_side_blocks)
{
    processing::Corners const turned{UPRIGHT[2], UPRIGHT[3], UPRIGHT[0], UPRIGHT[1]};
    std::array<Check, 5> checks = framing_checks(sighting(turned, patches(0.8)));
    EXPECT_EQ(checks[1].state, State::bad);
    EXPECT_TRUE(checks[1].detail.starts_with("Upside down")) << checks[1].detail;
    EXPECT_TRUE(blocks(checks));

    processing::Corners const side{{{300.0, 100.0}, {300.0, 300.0}, {180.0, 300.0}, {180.0, 100.0}}};
    checks = framing_checks(sighting(side, patches(0.8)));
    EXPECT_EQ(checks[1].state, State::bad);
    EXPECT_TRUE(checks[1].detail.starts_with("On its side")) << checks[1].detail;
}

TEST(FramingChecks, a_small_chart_warns)
{
    processing::Corners const small{{{100.0, 100.0}, {150.0, 100.0}, {150.0, 130.0}, {100.0, 130.0}}};
    std::array<Check, 5> const checks = framing_checks(sighting(small, patches(0.8)));
    EXPECT_EQ(checks[2].state, State::warn);
    EXPECT_TRUE(checks[2].detail.starts_with("10% of the image width. Move closer")) << checks[2].detail;
    EXPECT_FALSE(blocks(checks));
    EXPECT_TRUE(warns(checks));
}

TEST(FramingChecks, a_darker_side_of_the_grey_row_warns)
{
    processing::Patches seen = patches(0.8);
    for (std::size_t patch = 20; patch < processing::PATCHES; ++patch)
    {
        for (uint64_t& sum : seen.sums[patch])
        {
            sum = static_cast<uint64_t>(std::round(code(0.5 * linear(static_cast<double>(sum) / PIXELS)))) * PIXELS;
        }
    }
    std::array<Check, 5> const checks = framing_checks(sighting(UPRIGHT, seen));
    EXPECT_EQ(checks[3].state, State::warn);
    EXPECT_TRUE(checks[3].detail.starts_with("The right side of the grey row is 50% darker")) << checks[3].detail;
}

TEST(FramingChecks, a_patch_far_brighter_than_the_grey_row_shows_glare)
{
    processing::Patches seen = patches(0.8);
    set(seen, 5, 200.0); // bluish green as bright as a light grey
    set(seen, 0, 251.0);
    seen.clipped[0] = true;
    std::array<Check, 5> const checks = framing_checks(sighting(UPRIGHT, seen));
    EXPECT_EQ(checks[4].state, State::warn);
    EXPECT_TRUE(checks[4].detail.starts_with("Glare on Dark skin, Bluish green.")) << checks[4].detail;
}

TEST(Exposure, the_white_patch_sets_the_state_and_the_next_time)
{
    EXPECT_EQ(exposure_state(200.0, false), State::ok);
    EXPECT_EQ(exposure_state(120.0, false), State::warn);
    EXPECT_EQ(exposure_state(240.0, true), State::bad);
    EXPECT_EQ(exposure_state(252.0, false), State::bad);

    EXPECT_DOUBLE_EQ(exposure_for_white(10000.0, 252.0, true), 5000.0);
    EXPECT_NEAR(exposure_for_white(10000.0, WHITE_TARGET, false), 10000.0, 1e-6);
    double const darker = exposure_for_white(10000.0, 180.0, false);
    EXPECT_NEAR(darker, 10000.0 * linear(WHITE_TARGET) / linear(180.0), 1e-6);
    EXPECT_DOUBLE_EQ(exposure_for_white(10000.0, 5.0, false), 80000.0);
}

TEST(Exposure, a_reading_around_the_threshold_does_not_flip_the_state)
{
    State state = exposure_state(TOO_DARK + 20.0, false);
    ASSERT_EQ(state, State::ok);
    int flips = 0;
    for (int i = 0; i < 100; ++i)
    {
        double const white = TOO_DARK + ((i % 2 == 0) ? 5.0 : -5.0);
        State const next = exposure_state(white, false, state);
        if (next != state)
        {
            ++flips;
        }
        state = next;
    }
    EXPECT_EQ(flips, 0);
    EXPECT_EQ(state, State::ok);

    EXPECT_EQ(exposure_state(TOO_DARK - HOLD - 1.0, false, State::ok), State::warn);
    EXPECT_EQ(exposure_state(TOO_DARK + 5.0, false, State::warn), State::warn);
    EXPECT_EQ(exposure_state(TOO_DARK + HOLD, false, State::warn), State::ok);
    EXPECT_EQ(exposure_state(processing::CLIPPED - 3.0, false, State::bad), State::bad);
    EXPECT_EQ(exposure_state(processing::CLIPPED - HOLD - 1.0, false, State::bad), State::ok);
}

TEST(Exposure, brightest_code_takes_the_brightest_channel_mean)
{
    processing::Patches seen;
    seen.sums[WHITE_PATCH] = {2000, 2400, 2200};
    seen.pixels[WHITE_PATCH] = 10;
    EXPECT_DOUBLE_EQ(brightest_code(seen, WHITE_PATCH), 240.0);
    EXPECT_DOUBLE_EQ(brightest_code(seen, 0), 0.0);
}

TEST(PatchBox, is_the_box_measure_averages_clamped_to_the_frame)
{
    processing::Region const box = patch_box(UPRIGHT, 0, WIDTH, HEIGHT);
    EXPECT_EQ(box.x, 90u); // a pitch of 40, half a box of 10
    EXPECT_EQ(box.y, 90u);
    EXPECT_EQ(box.width, 21u);
    EXPECT_EQ(box.height, 21u);
    processing::Corners const edge{{{2.0, 2.0}, {202.0, 2.0}, {202.0, 122.0}, {2.0, 122.0}}};
    EXPECT_EQ(patch_box(edge, 0, WIDTH, HEIGHT).x, 0u);
    EXPECT_NEAR(chart_share(UPRIGHT, WIDTH), 40.0 * 6.6 / WIDTH, 1e-9);
}

TEST(FramingChecks, colour_patches_clipping_with_white_is_exposure_not_glare)
{
    processing::Patches seen = patches(0.8);
    set(seen, 6, 252.0);
    seen.clipped[6] = true;
    set(seen, WHITE_PATCH, 254.0);
    seen.clipped[WHITE_PATCH] = true;
    std::array<Check, 5> const checks = framing_checks(sighting(UPRIGHT, seen));
    EXPECT_EQ(checks[4].state, State::wait);
    EXPECT_TRUE(checks[4].detail.starts_with("White clips")) << checks[4].detail;
}
