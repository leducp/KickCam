#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

#include "kickcam/fake/Scene.h"

using namespace kickcam;
using namespace kickcam::fake;

namespace
{
    std::vector<float> scene_of(Pattern pattern, uint32_t width, uint32_t height)
    {
        std::vector<float> scene(std::size_t{width} * height * 3, -1.0f);
        render(pattern, width, height, scene);
        return scene;
    }

    float at(std::vector<float> const& scene, uint32_t width, double x, double y, std::size_t c)
    {
        return scene[(static_cast<std::size_t>(std::lround(y)) * width + static_cast<std::size_t>(std::lround(x))) * 3 + c];
    }
}

TEST(Scene, every_pattern_fills_the_scene_within_white)
{
    for (Pattern pattern : {Pattern::color_checker, Pattern::siemens_star, Pattern::zone_plate, Pattern::color_bars, Pattern::gradient})
    {
        std::vector<float> const scene = scene_of(pattern, 96, 64);
        EXPECT_TRUE(std::ranges::all_of(scene, [](float v) { return v >= 0.0f and v <= 1.0f; })) << static_cast<int>(pattern);
    }
}

TEST(Scene, color_checker_patches_hold_their_references_at_the_corners_given)
{
    uint32_t const width = 300;
    uint32_t const height = 200;
    std::vector<float> const scene = scene_of(Pattern::color_checker, width, height);
    auto const centres = processing::patch_centres(checker_corners(width, height));
    for (std::size_t patch = 0; patch < processing::PATCHES; ++patch)
    {
        for (std::size_t c = 0; c < 3; ++c)
        {
            float const reference = srgb_to_linear(processing::CHECKER_SRGB[patch][c] / 255.0f);
            EXPECT_EQ(at(scene, width, centres[patch].x, centres[patch].y, c), reference) << patch;
        }
    }
    EXPECT_FLOAT_EQ(at(scene, width, 0, 0, 1), 0.18f);
}

TEST(Scene, gradient_rises_from_left_to_right)
{
    std::vector<float> const scene = scene_of(Pattern::gradient, 8, 2);
    for (uint32_t x = 0; x < 8; ++x)
    {
        EXPECT_FLOAT_EQ(at(scene, 8, x, 1, 0), (x + 0.5f) / 8.0f);
        EXPECT_EQ(at(scene, 8, x, 1, 0), at(scene, 8, x, 1, 2));
    }
}

TEST(Scene, color_bars_run_from_white_to_black)
{
    std::vector<float> const scene = scene_of(Pattern::color_bars, 16, 2);
    EXPECT_EQ(at(scene, 16, 0, 0, 0), 0.75f);
    EXPECT_EQ(at(scene, 16, 2, 0, 2), 0.0f); // yellow
    EXPECT_EQ(at(scene, 16, 15, 1, 1), 0.0f);
}

TEST(Scene, zone_plate_is_bright_at_the_centre)
{
    std::vector<float> const scene = scene_of(Pattern::zone_plate, 64, 64);
    EXPECT_NEAR(at(scene, 64, 31.5, 31.5, 0), 0.95f, 0.01f);
}

TEST(Scene, siemens_star_alternates_spokes_inside_its_circle)
{
    std::vector<float> const scene = scene_of(Pattern::siemens_star, 200, 200);
    EXPECT_FLOAT_EQ(at(scene, 200, 0, 0, 0), 0.18f);
    double const r = 80.0;
    double const sector = std::numbers::pi / 36.0;
    float const one = at(scene, 200, 100 + r * std::cos(0.5 * sector) - 0.5, 100 + r * std::sin(0.5 * sector) - 0.5, 0);
    float const next = at(scene, 200, 100 + r * std::cos(1.5 * sector) - 0.5, 100 + r * std::sin(1.5 * sector) - 0.5, 0);
    EXPECT_GT(std::abs(one - next), 0.5f);
}

TEST(Scene, srgb_round_trips)
{
    for (float code : {0.0f, 0.02f, 0.5f, 1.0f})
    {
        EXPECT_NEAR(linear_to_srgb(srgb_to_linear(code)), code, 1e-5f);
    }
    EXPECT_NEAR(srgb_to_linear(0.5f), 0.214f, 1e-3f);
}
