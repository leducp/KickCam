#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <numbers>
#include <random>
#include <vector>

#include "kickcam/PixelFormat.h"
#include "kickcam/processing/ColorChecker.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::processing;

namespace
{
    constexpr uint32_t WIDTH = 320;
    constexpr uint32_t HEIGHT = 240;
    constexpr double PITCH = 40.0;
    constexpr Corners CORNERS{
        {{50.0, 40.0}, {50.0 + 5 * PITCH, 40.0}, {50.0 + 5 * PITCH, 40.0 + 3 * PITCH}, {50.0, 40.0 + 3 * PITCH}}};

    using Rgb = std::array<double, 3>;
    using Chart = std::array<Rgb, PATCHES>;

    constexpr std::array<double, 9> TRUE_MATRIX{1.6, -0.4, -0.2, -0.3, 1.5, -0.2, -0.1, -0.6, 1.7};
    constexpr Rgb TINT{0.8, 1.0, 1.25};
    constexpr double EXPOSURE = 0.7;

    double to_linear(double code)
    {
        double const unit = code / 255.0;
        if (unit <= 0.04045)
        {
            return unit / 12.92;
        }
        return std::pow((unit + 0.055) / 1.055, 2.4);
    }

    uint8_t to_code(double linear, Curve curve)
    {
        double encoded = std::clamp(linear, 0.0, 1.0);
        if (curve == Curve::srgb)
        {
            encoded = 12.92 * encoded;
            if (linear > 0.0031308)
            {
                encoded = 1.055 * std::pow(std::min(linear, 1.0), 1.0 / 2.4) - 0.055;
            }
        }
        return static_cast<uint8_t>(std::lround(encoded * 255.0));
    }

    Chart seen_through(std::array<double, 9> const& mix)
    {
        Chart chart;
        for (std::size_t patch = 0; patch < PATCHES; ++patch)
        {
            for (std::size_t i = 0; i < 3; ++i)
            {
                double value = 0.0;
                for (std::size_t j = 0; j < 3; ++j)
                {
                    value += mix[3 * i + j] * to_linear(CHECKER_SRGB[patch][j]);
                }
                chart[patch][i] = std::max(value, 0.0);
            }
        }
        return chart;
    }

    Chart seen_by_the_camera()
    {
        std::array<double, 9> const& m = TRUE_MATRIX;
        std::array<double, 9> inverse{m[4] * m[8] - m[5] * m[7], m[2] * m[7] - m[1] * m[8], m[1] * m[5] - m[2] * m[4],
                                      m[5] * m[6] - m[3] * m[8], m[0] * m[8] - m[2] * m[6], m[2] * m[3] - m[0] * m[5],
                                      m[3] * m[7] - m[4] * m[6], m[1] * m[6] - m[0] * m[7], m[0] * m[4] - m[1] * m[3]};
        double const determinant = m[0] * inverse[0] + m[1] * inverse[3] + m[2] * inverse[6];
        for (std::size_t i = 0; i < inverse.size(); ++i)
        {
            inverse[i] *= TINT[i / 3] * EXPOSURE / determinant;
        }
        return seen_through(inverse);
    }

    std::vector<uint8_t> render(Chart const& chart, Curve curve = Curve::srgb)
    {
        std::vector<uint8_t> image(WIDTH * HEIGHT * 3, 30);
        std::array<Point, PATCHES> const centres = patch_centres(CORNERS);
        int const half = static_cast<int>(PITCH) / 2 - 4;
        for (std::size_t patch = 0; patch < PATCHES; ++patch)
        {
            int const cx = static_cast<int>(centres[patch].x);
            int const cy = static_cast<int>(centres[patch].y);
            for (int y = cy - half; y < cy + half; ++y)
            {
                for (int x = cx - half; x < cx + half; ++x)
                {
                    for (std::size_t c = 0; c < 3; ++c)
                    {
                        std::size_t const pixel = static_cast<std::size_t>(y) * WIDTH + static_cast<std::size_t>(x);
                        image[pixel * 3 + c] = to_code(chart[patch][c], curve);
                    }
                }
            }
        }
        return image;
    }

    Patches measured(std::vector<uint8_t>& image)
    {
        Patches patches;
        EXPECT_TRUE(measure(frame_of(image, pfnc::RGB8, WIDTH, HEIGHT), CORNERS, patches));
        return patches;
    }

    Settings developed(Curve curve = Curve::srgb)
    {
        Settings settings;
        settings.gains = {2.0f, 1.5f, 0.5f};
        settings.curve = curve;
        return settings;
    }

    void expect_true_matrix(ColorFit const& fitted)
    {
        for (std::size_t i = 0; i < TRUE_MATRIX.size(); ++i)
        {
            EXPECT_NEAR(fitted.matrix[i], TRUE_MATRIX[i], 0.05) << i;
        }
    }
    struct Scene
    {
        double pitch;
        double angle;      // radians, clockwise on the image
        int noise{6};      // codes, uniform on each channel
        double frame{25.0}; // the chart's border
        int blur{2};       // box radius, pixels
        double keystone{0.0}; // the bottom row wider than the top by twice this share
    };

    constexpr int PHOTO_WIDTH = 640;
    constexpr int PHOTO_HEIGHT = 480;
    constexpr Point CHART_CENTRE{330.0, 230.0};

    Point placed(Scene const& scene, double column, double row)
    {
        double const u = (column - 2.5) * (1.0 + scene.keystone * (row - 1.5) / 1.5) * scene.pitch;
        double const v = (row - 1.5) * scene.pitch;
        return {CHART_CENTRE.x + std::cos(scene.angle) * u - std::sin(scene.angle) * v,
                CHART_CENTRE.y + std::sin(scene.angle) * u + std::cos(scene.angle) * v};
    }

    Corners truth(Scene const& scene)
    {
        return {placed(scene, 0, 0), placed(scene, 5, 0), placed(scene, 5, 3), placed(scene, 0, 3)};
    }

    std::vector<uint8_t> photograph(Chart const& chart, Scene const& scene, double columns = 6)
    {
        std::vector<double> sharp(PHOTO_WIDTH * PHOTO_HEIGHT * 3, 110.0);
        for (int y = 0; y < PHOTO_HEIGHT; ++y)
        {
            for (int x = 0; x < PHOTO_WIDTH; ++x)
            {
                double* code = &sharp[static_cast<std::size_t>(y * PHOTO_WIDTH + x) * 3];
                double const dx = x - CHART_CENTRE.x;
                double const dy = y - CHART_CENTRE.y;
                double const t = (-std::sin(scene.angle) * dx + std::cos(scene.angle) * dy) / scene.pitch + 1.5;
                double const across = (std::cos(scene.angle) * dx + std::sin(scene.angle) * dy) / scene.pitch;
                double const s = across / (1.0 + scene.keystone * (t - 1.5) / 1.5) + 2.5;
                double const column = std::round(s);
                double const row = std::round(t);
                if (s > -0.75 and s < 5.75 and t > -0.75 and t < 3.75)
                {
                    std::fill_n(code, 3, scene.frame);
                    bool const inside = std::abs(s - column) < 0.4 and std::abs(t - row) < 0.4;
                    if (inside and column >= 0 and column < columns and row >= 0 and row <= 3)
                    {
                        for (std::size_t c = 0; c < 3; ++c)
                        {
                            code[c] = to_code(chart[static_cast<std::size_t>(row * 6 + column)][c], Curve::srgb);
                        }
                    }
                }
                else if (x < 0.8 * scene.pitch and y % 200 < 0.8 * scene.pitch)
                {
                    code[0] = 200.0;
                    code[1] = 60.0;
                    code[2] = 60.0;
                }
            }
        }

        std::vector<uint8_t> image(sharp.size());
        std::mt19937 random{7};
        int const r = scene.blur;
        for (int y = 0; y < PHOTO_HEIGHT; ++y)
        {
            for (int x = 0; x < PHOTO_WIDTH; ++x)
            {
                for (int c = 0; c < 3; ++c)
                {
                    double sum = 0.0;
                    int count = 0;
                    for (int j = std::max(0, y - r); j <= std::min(PHOTO_HEIGHT - 1, y + r); ++j)
                    {
                        for (int i = std::max(0, x - r); i <= std::min(PHOTO_WIDTH - 1, x + r); ++i)
                        {
                            sum += sharp[static_cast<std::size_t>((j * PHOTO_WIDTH + i) * 3 + c)];
                            ++count;
                        }
                    }
                    int const noise = static_cast<int>(random() % static_cast<unsigned>(2 * scene.noise + 1)) - scene.noise;
                    int const code = static_cast<int>(std::lround(sum / count)) + noise;
                    image[static_cast<std::size_t>((y * PHOTO_WIDTH + x) * 3 + c)] = static_cast<uint8_t>(std::clamp(code, 0, 255));
                }
            }
        }
        return image;
    }

    void expect_corners(result<Corners> const& found, Corners const& expected, double tolerance)
    {
        ASSERT_TRUE(found) << found.error().message();
        for (std::size_t k = 0; k < expected.size(); ++k)
        {
            EXPECT_NEAR((*found)[k].x, expected[k].x, tolerance) << k;
            EXPECT_NEAR((*found)[k].y, expected[k].y, tolerance) << k;
        }
    }

}

TEST(ColorChecker, patch_centres_run_row_by_row_from_dark_skin)
{
    std::array<Point, PATCHES> const centres = patch_centres(CORNERS);
    for (auto [patch, corner] : {std::pair{0u, 0u}, std::pair{5u, 1u}, std::pair{23u, 2u}, std::pair{18u, 3u}})
    {
        EXPECT_DOUBLE_EQ(centres[patch].x, CORNERS[corner].x) << patch;
        EXPECT_DOUBLE_EQ(centres[patch].y, CORNERS[corner].y) << patch;
    }
    EXPECT_DOUBLE_EQ(centres[7].x, 50.0 + PITCH);
    EXPECT_DOUBLE_EQ(centres[7].y, 40.0 + PITCH);

    Corners const skewed{{{10.0, 0.0}, {60.0, 10.0}, {70.0, 40.0}, {0.0, 30.0}}};
    Point const middle = patch_centres(skewed)[2 * 6 + 3]; // u = 3/5, v = 2/3
    EXPECT_NEAR(middle.x, (2.0 / 15) * 10.0 + (3.0 / 15) * 60.0 + (6.0 / 15) * 70.0, 1e-12);
    EXPECT_NEAR(middle.y, (3.0 / 15) * 10.0 + (6.0 / 15) * 40.0 + (4.0 / 15) * 30.0, 1e-12);
}

TEST(ColorChecker, measure_averages_a_box_of_half_a_pitch)
{
    Chart const chart = seen_by_the_camera();
    std::vector<uint8_t> image = render(chart);
    Patches const patches = measured(image);
    for (std::size_t patch = 0; patch < PATCHES; ++patch)
    {
        EXPECT_EQ(patches.pixels[patch], 21u * 21u);
        for (std::size_t c = 0; c < 3; ++c)
        {
            EXPECT_EQ(patches.sums[patch][c], 21u * 21u * to_code(chart[patch][c], Curve::srgb)) << patch;
        }
        EXPECT_FALSE(patches.clipped[patch]);
    }

    std::vector<uint8_t> swapped = image;
    for (std::size_t i = 0; i < swapped.size(); i += 3)
    {
        std::swap(swapped[i], swapped[i + 2]);
    }
    Patches bgr;
    ASSERT_TRUE(measure(frame_of(swapped, pfnc::BGR8, WIDTH, HEIGHT), CORNERS, bgr));
    EXPECT_EQ(bgr.sums, patches.sums);
}

TEST(ColorChecker, measure_accumulates_frames_and_a_clip_in_any_of_them)
{
    std::vector<uint8_t> calm = render(seen_by_the_camera());
    std::vector<uint8_t> brighter = calm;
    for (uint8_t& code : brighter)
    {
        code = static_cast<uint8_t>(code + 3);
    }
    std::vector<uint8_t> flashed = calm;
    Point const white = patch_centres(CORNERS)[18];
    flashed[(static_cast<std::size_t>(white.y) * WIDTH + static_cast<std::size_t>(white.x)) * 3 + 1] = CLIPPED;

    Patches whole;
    Patches const first = measured(calm);
    for (std::vector<uint8_t>* image : {&calm, &brighter, &flashed})
    {
        ASSERT_TRUE(measure(frame_of(*image, pfnc::RGB8, WIDTH, HEIGHT), CORNERS, whole));
    }
    EXPECT_EQ(whole.pixels[0], 3 * first.pixels[0]);
    EXPECT_EQ(whole.sums[0][2], 3 * first.sums[0][2] + 3 * first.pixels[0]);
    for (std::size_t patch = 0; patch < PATCHES; ++patch)
    {
        EXPECT_EQ(whole.clipped[patch], patch == 18) << patch;
    }
}

TEST(ColorChecker, measure_refuses_what_it_cannot_sample)
{
    std::vector<uint8_t> image = render(seen_by_the_camera());
    Patches patches;
    Corners off = CORNERS;
    off[2] = {WIDTH - 5.0, HEIGHT - 5.0};
    EXPECT_EQ(error_of(measure(frame_of(image, pfnc::RGB8, WIDTH, HEIGHT), off, patches)), Errc::out_of_range);
    EXPECT_EQ(error_of(measure(frame_of(image, pfnc::Mono8, WIDTH, HEIGHT), CORNERS, patches)), Errc::not_implemented);
    EXPECT_EQ(error_of(measure(frame_of(image, pfnc::RGB8, WIDTH, HEIGHT + 1), CORNERS, patches)), Errc::out_of_range);
    EXPECT_EQ(patches.pixels, (std::array<uint64_t, PATCHES>{}));
}

TEST(ColorChecker, fit_recovers_the_matrix_and_the_white_balance)
{
    for (Curve curve : {Curve::srgb, Curve::linear})
    {
        std::vector<uint8_t> image = render(seen_by_the_camera(), curve);
        Settings const settings = developed(curve);
        auto fitted = fit(measured(image), settings);
        ASSERT_TRUE(fitted);

        for (std::size_t c = 0; c < 3; ++c)
        {
            EXPECT_NEAR(fitted->gains[c], settings.gains[c] * TINT[1] / TINT[c], 0.02 * settings.gains[c]);
        }
        expect_true_matrix(*fitted);
        for (std::size_t row = 0; row < 3; ++row)
        {
            EXPECT_NEAR(fitted->matrix[3 * row] + fitted->matrix[3 * row + 1] + fitted->matrix[3 * row + 2], 1.0, 1e-5);
        }
        EXPECT_EQ(fitted->used, (std::array<bool, PATCHES>{true, true, true, true, true, true, true, true, true, true, true, true,
                                                           true, true, true, true, true, true, true, true, true, true, true, true}));
        EXPECT_LT(fitted->after.mean, 1.5); // linear 8-bit codes quantize the shadows coarsely
        EXPECT_LT(fitted->after.max, 3.0);
        EXPECT_GT(fitted->before.mean, 5.0);
        EXPECT_GE(fitted->before.max, fitted->before.mean);
    }
}

TEST(ColorChecker, fit_leaves_out_clipped_and_black_patches)
{
    Chart chart = seen_by_the_camera();
    chart[18] = {1.2, 1.2, 1.2};
    chart[17] = {0.0, 0.2, 0.3};
    std::vector<uint8_t> image = render(chart);
    Patches const patches = measured(image);
    EXPECT_TRUE(patches.clipped[18]);
    EXPECT_TRUE(patches.clipped[17]); // crushed: a channel at code 0
    auto fitted = fit(patches, developed());
    ASSERT_TRUE(fitted);
    EXPECT_FALSE(fitted->used[18]);
    EXPECT_FALSE(fitted->used[17]);
    EXPECT_TRUE(fitted->used[16]);
    expect_true_matrix(*fitted);
}

TEST(ColorChecker, fit_removes_an_offset_the_camera_adds_per_colour)
{
    constexpr Rgb OFFSET{0.06, 0.03, 0.045};
    Chart chart = seen_by_the_camera();
    for (Rgb& patch : chart)
    {
        for (std::size_t c = 0; c < 3; ++c)
        {
            patch[c] += OFFSET[c];
        }
    }
    std::vector<uint8_t> image = render(chart);
    Settings const settings = developed();
    auto fitted = fit(measured(image), settings);
    ASSERT_TRUE(fitted);
    for (std::size_t c = 0; c < 3; ++c)
    {
        // Developed values carry the gains: in settings units the offset is divided by them.
        EXPECT_NEAR(fitted->black_offsets[c], OFFSET[c] / settings.gains[c], 0.1 * OFFSET[c] / settings.gains[c]) << c;
    }
    expect_true_matrix(*fitted);
    EXPECT_LT(fitted->after.mean, 1.5);
    EXPECT_GT(fitted->before.mean, fitted->after.mean + 3.0);

    std::vector<uint8_t> clean = render(seen_by_the_camera());
    auto plain = fit(measured(clean), settings);
    ASSERT_TRUE(plain);
    for (std::size_t c = 0; c < 3; ++c)
    {
        EXPECT_LT(plain->black_offsets[c], 0.003f) << c;
    }
}

TEST(ColorChecker, fit_needs_two_greys_and_twelve_patches)
{
    Chart chart = seen_by_the_camera();
    for (std::size_t patch = 18; patch < 23; ++patch)
    {
        chart[patch] = {1.2, 1.2, 1.2};
    }
    std::vector<uint8_t> image = render(chart);
    EXPECT_EQ(error_of(fit(measured(image), developed())), Errc::not_available);

    chart = seen_by_the_camera();
    for (std::size_t patch = 0; patch < 13; ++patch)
    {
        chart[patch] = {1.2, 1.2, 1.2};
    }
    image = render(chart);
    EXPECT_EQ(error_of(fit(measured(image), developed())), Errc::not_available);
    chart[12] = seen_by_the_camera()[12];
    image = render(chart);
    EXPECT_TRUE(fit(measured(image), developed()));
}

TEST(ColorChecker, fit_refuses_a_coefficient_past_the_settings_bound)
{
    // A chart seen almost grey needs a mix far past MAX_COEFFICIENT.
    std::array<double, 9> desaturate;
    constexpr Rgb WEIGHTS{0.299, 0.587, 0.114};
    for (std::size_t i = 0; i < desaturate.size(); ++i)
    {
        desaturate[i] = 0.9 * WEIGHTS[i % 3];
        if (i % 4 == 0)
        {
            desaturate[i] += 0.1;
        }
    }
    std::vector<uint8_t> image = render(seen_through(desaturate));
    EXPECT_EQ(error_of(fit(measured(image), developed())), Errc::out_of_range);
}

TEST(ColorChecker, fit_refuses_frames_developed_with_a_matrix_or_a_gamma)
{
    std::vector<uint8_t> image = render(seen_by_the_camera());
    Settings settings = developed();
    settings.matrix[1] = 0.1f;
    EXPECT_EQ(error_of(fit(measured(image), settings)), Errc::invalid_parameter);
    settings = developed();
    settings.gamma = 1.5f;
    EXPECT_EQ(error_of(fit(measured(image), settings)), Errc::invalid_parameter);
}

TEST(ColorChecker, find_corners_at_any_scale_and_quarter_turn)
{
    Chart const chart = seen_by_the_camera();
    for (double pitch : {16.0, 30.0, 60.0})
    {
        for (double angle : {0.0, 0.15, -0.1, std::numbers::pi, std::numbers::pi / 2 + 0.05, -std::numbers::pi / 2})
        {
            Scene const scene{pitch, angle};
            std::vector<uint8_t> image = photograph(chart, scene);
            SCOPED_TRACE(std::to_string(pitch) + " " + std::to_string(angle));
            expect_corners(find_corners(frame_of(image, pfnc::RGB8, PHOTO_WIDTH, PHOTO_HEIGHT)), truth(scene), 0.05 * pitch);
        }
    }
}

TEST(ColorChecker, find_corners_feed_the_fit)
{
    // The black patch close to the border merges with it: its corner comes from the others, in perspective.
    Scene const scene{40.0, 0.08, 6, 38.0, 1, 0.1};
    std::vector<uint8_t> image = photograph(seen_by_the_camera(), scene);
    Frame const frame = frame_of(image, pfnc::RGB8, PHOTO_WIDTH, PHOTO_HEIGHT);
    auto corners = find_corners(frame);
    expect_corners(corners, truth(scene), 1.0);
    ASSERT_TRUE(corners);
    Patches patches;
    ASSERT_TRUE(measure(frame, *corners, patches));
    auto fitted = fit(patches, Settings{.curve = Curve::srgb});
    ASSERT_TRUE(fitted);
    expect_true_matrix(*fitted);
}

TEST(ColorChecker, find_corners_needs_the_whole_chart)
{
    Chart const chart = seen_by_the_camera();
    std::vector<uint8_t> image = photograph(chart, {30.0, 0.0}, 5);
    EXPECT_EQ(error_of(find_corners(frame_of(image, pfnc::RGB8, PHOTO_WIDTH, PHOTO_HEIGHT))), Errc::not_available);
    Chart bright_dark_skin = chart;
    bright_dark_skin[0] = {0.95, 0.95, 0.95};
    image = photograph(bright_dark_skin, {30.0, 0.0});
    EXPECT_EQ(error_of(find_corners(frame_of(image, pfnc::RGB8, PHOTO_WIDTH, PHOTO_HEIGHT))), Errc::not_available);
    std::vector<uint8_t> blank(PHOTO_WIDTH * PHOTO_HEIGHT * 3, 90);
    EXPECT_EQ(error_of(find_corners(frame_of(blank, pfnc::RGB8, PHOTO_WIDTH, PHOTO_HEIGHT))), Errc::not_available);
    EXPECT_EQ(error_of(find_corners(frame_of(blank, pfnc::Mono8, PHOTO_WIDTH, PHOTO_HEIGHT))), Errc::not_implemented);
    EXPECT_EQ(error_of(find_corners(frame_of(blank, pfnc::RGB8, PHOTO_WIDTH, PHOTO_HEIGHT + 1))), Errc::out_of_range);
}
