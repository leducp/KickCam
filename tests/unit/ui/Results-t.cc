#include <gtest/gtest.h>

#include <string>

#include "Results.h"

using namespace kickcam;
using namespace kickcam::ui;

namespace
{
    // Every patch used at error 1 after, 6 before, but the white clipped and cyan the worst.
    processing::ColorFit fitted()
    {
        processing::ColorFit fit{};
        for (std::size_t patch = 0; patch < processing::PATCHES; ++patch)
        {
            fit.used[patch] = patch != 18;
            if (fit.used[patch])
            {
                fit.patches[patch] = {{0.2, 0.2, 0.2}, {0.18, 0.18, 0.18}, 6.0, 1.0};
            }
        }
        fit.patches[17].error_after = 4.0;
        fit.before = {6.0, 6.0};
        fit.after = {1.2, 4.0};
        return fit;
    }
}

TEST(Results, grades_follow_the_quality_scale)
{
    EXPECT_EQ(grade_of(1.99), Grade::excellent);
    EXPECT_EQ(grade_of(2.0), Grade::good);
    EXPECT_EQ(grade_of(4.99), Grade::good);
    EXPECT_EQ(grade_of(5.0), Grade::visible);
    EXPECT_EQ(grade_of(10.0), Grade::poor);
    EXPECT_STREQ(name(Grade::visible), "Visible");
    EXPECT_FLOAT_EQ(scale_position(1.0), 0.125f);
    EXPECT_FLOAT_EQ(scale_position(2.0), 0.25f);
    EXPECT_FLOAT_EQ(scale_position(3.5), 0.375f);
    EXPECT_FLOAT_EQ(scale_position(7.5), 0.625f);
    EXPECT_FLOAT_EQ(scale_position(12.5), 0.875f);
    EXPECT_FLOAT_EQ(scale_position(40.0), 1.0f);
    EXPECT_FLOAT_EQ(scale_position(-1.0), 0.0f);
}

TEST(Results, swatches_hold_before_reference_and_after)
{
    Summary const summary = summarise(fitted());
    EXPECT_EQ(summary.verdict, Grade::excellent);
    EXPECT_EQ(summary.used, 23);
    EXPECT_EQ(summary.worst, 17u);
    Swatch const& grey = summary.swatches[21];
    EXPECT_TRUE(grey.used);
    EXPECT_EQ(grey.reference, (Rgb8{122, 122, 121}));
    EXPECT_EQ(grey.before, (Rgb8{124, 124, 124}));
    EXPECT_EQ(grey.after, (Rgb8{118, 118, 118}));
    EXPECT_EQ(grey.grade, Grade::excellent);
    Swatch const& white = summary.swatches[18];
    EXPECT_FALSE(white.used);
    EXPECT_EQ(white.after, white.reference);
}

TEST(Results, hints_name_what_was_left_out_and_why_cyan_is_worst)
{
    Summary const summary = summarise(fitted());
    ASSERT_EQ(summary.hints.size(), 2u);
    EXPECT_TRUE(summary.hints[0].starts_with("White was left out")) << summary.hints[0];
    EXPECT_TRUE(summary.hints[1].starts_with("Cyan is hard")) << summary.hints[1];

    processing::ColorFit poor = fitted();
    poor.used[18] = true;
    poor.used[0] = false;
    poor.after.mean = 6.0;
    Summary const worse = summarise(poor);
    ASSERT_EQ(worse.hints.size(), 3u);
    EXPECT_EQ(worse.hints[0], "Not used: Dark skin. A channel clipped or was crushed to black in a frame.");
    EXPECT_TRUE(worse.hints[2].starts_with("An average over 5")) << worse.hints[2];
    EXPECT_EQ(worse.verdict, Grade::visible);
}

TEST(Results, describe_gives_the_values_behind_a_swatch)
{
    Summary const summary = summarise(fitted());
    EXPECT_EQ(describe(summary.swatches[21], 21),
              "Neutral 5\nReference 122, 122, 121\nBefore 124, 124, 124   error 6.0\nAfter 118, 118, 118   error 1.0 (excellent)");
    EXPECT_TRUE(describe(summary.swatches[18], 18).ends_with("Not used: a channel clipped or was crushed to black."));
}

TEST(Results, stack_moves_overlapping_labels_to_the_next_line)
{
    using Lines = std::vector<std::size_t>;
    EXPECT_EQ(stack(std::vector<Span>{{0.0f, 10.0f}, {20.0f, 30.0f}, {10.0f, 20.0f}}), (Lines{0, 0, 0}));
    EXPECT_EQ(stack(std::vector<Span>{{0.0f, 10.0f}, {5.0f, 15.0f}, {8.0f, 18.0f}}), (Lines{0, 1, 2}));
    EXPECT_EQ(stack(std::vector<Span>{{0.0f, 10.0f}, {5.0f, 15.0f}, {12.0f, 18.0f}}), (Lines{0, 1, 0}));
}

TEST(Results, encode_is_srgb_clamped)
{
    EXPECT_EQ(encode(0.0), 0);
    EXPECT_EQ(encode(1.0), 255);
    EXPECT_EQ(encode(2.0), 255);
    EXPECT_EQ(encode(-1.0), 0);
    EXPECT_EQ(encode(0.18), 118);
}
