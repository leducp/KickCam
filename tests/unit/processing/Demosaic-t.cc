#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <format>
#include <limits>
#include <vector>

#include "kickcam/PixelFormat.h"
#include "kickcam/processing/Demosaic.h"
#include "kickcam/processing/Format.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::processing;

namespace
{
    using Pixel = std::array<uint8_t, 3>;

    std::vector<uint8_t> convert(Frame const& frame, Settings const& settings = {})
    {
        Demosaic demosaic{frame.width};
        std::vector<uint8_t> out(*image_bytes(settings.pixel_format, frame.width, frame.height));
        EXPECT_TRUE(demosaic.convert(frame, settings, out));
        return out;
    }

    std::vector<Settings> variants()
    {
        Settings mixed;
        mixed.matrix = {1.5f, -0.3f, -0.2f, -0.25f, 1.5f, -0.25f, 0.0f, -0.5f, 1.5f};
        mixed.curve = Curve::srgb;
        Settings fast;
        fast.detail.interpolation = Interpolation::bilinear;
        Settings fast_mixed = mixed;
        fast_mixed.detail.interpolation = Interpolation::bilinear;
        Settings filtered;
        filtered.detail.false_colour = FalseColour::median;
        Settings filtered_mixed = mixed;
        filtered_mixed.detail = {.false_colour = FalseColour::median, .median_passes = MAX_MEDIAN_PASSES};
        Settings fast_filtered = fast;
        fast_filtered.detail = {.interpolation = Interpolation::bilinear, .false_colour = FalseColour::median, .median_passes = 2};
        Settings gbtf_filtered = mixed;
        gbtf_filtered.detail = {.interpolation = Interpolation::gbtf, .false_colour = FalseColour::median};
        Settings mlri_filtered = mixed;
        mlri_filtered.detail = {.interpolation = Interpolation::mlri, .false_colour = FalseColour::median, .median_passes = 2};
        Settings guided;
        guided.detail.false_colour = FalseColour::guided;
        Settings fast_guided = fast_mixed;
        fast_guided.detail.false_colour = FalseColour::guided;
        Settings gbtf_guided = mixed;
        gbtf_guided.detail = {.interpolation = Interpolation::gbtf, .false_colour = FalseColour::guided};
        Settings mlri_guided;
        mlri_guided.detail = {.interpolation = Interpolation::mlri, .false_colour = FalseColour::guided};
        Settings guided_three = mixed;
        guided_three.detail = {.false_colour = FalseColour::guided, .guided_window = GuidedWindow::three};
        Settings gbtf_guided_three;
        gbtf_guided_three.detail = {.interpolation = Interpolation::gbtf, .false_colour = FalseColour::guided,
                                    .guided_window = GuidedWindow::three};
        return {Settings{}, mixed, fast, fast_mixed, filtered, filtered_mixed, fast_filtered, gbtf_filtered, mlri_filtered,
                guided, fast_guided, gbtf_guided, mlri_guided, guided_three, gbtf_guided_three};
    }

    double srgb(double linear)
    {
        if (linear <= 0.0031308)
        {
            return 12.92 * linear;
        }
        return 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
    }

    Pixel pixel(std::vector<uint8_t> const& out, uint32_t width, uint32_t x, uint32_t y)
    {
        std::size_t const at = (std::size_t{y} * width + x) * 3;
        return {out[at], out[at + 1], out[at + 2]};
    }
}

TEST(Demosaic, flat_colour_comes_out_exact_for_every_layout_and_phase)
{
    // Every sample depth represents these thirds of full scale exactly.
    for (uint32_t pixel_format : BAYER)
    {
        Format const format = *format_of(pixel_format);
        uint16_t const full = static_cast<uint16_t>(full_scale(format.depth));
        std::vector<uint8_t> payload = encode(mosaic(format, 8, 6, {static_cast<uint16_t>(full / 3), static_cast<uint16_t>(full / 3 * 2), full}),
                                              8, format.depth);
        for (Interpolation interpolation : {Interpolation::malvar, Interpolation::bilinear, Interpolation::gbtf, Interpolation::mlri})
        {
            Settings settings;
            settings.detail.interpolation = interpolation;
            std::vector<uint8_t> const out = convert(frame_of(payload, pixel_format, 8, 6), settings);
            for (uint32_t y = 0; y < 6; ++y)
            {
                for (uint32_t x = 0; x < 8; ++x)
                {
                    ASSERT_EQ(pixel(out, 8, x, y), (Pixel{85, 170, 255})) << std::hex << pixel_format << std::dec << " at " << x << "," << y;
                }
            }
        }
    }
}

TEST(Demosaic, bilinear_matches_malvar_on_flat_colours)
{
    for (uint32_t pixel_format : BAYER)
    {
        Format const format = *format_of(pixel_format);
        uint16_t const full = static_cast<uint16_t>(full_scale(format.depth));
        std::vector<uint8_t> payload = encode(mosaic(format, 8, 6, {static_cast<uint16_t>(full / 7), static_cast<uint16_t>(full / 2),
                                                                    static_cast<uint16_t>(full / 41)}),
                                              8, format.depth);
        Frame const frame = frame_of(payload, pixel_format, 8, 6);
        for (std::array<float, 9> const& matrix : {IDENTITY, std::array<float, 9>{1.6f, -0.4f, -0.2f, -0.3f, 1.5f, -0.2f, -0.1f, -0.5f, 1.6f}})
        {
            Settings settings;
            settings.black = 0.01f;
            settings.white = 0.9f;
            settings.gains = {1.8f, 1.0f, 1.5f};
            settings.matrix = matrix;
            settings.curve = Curve::srgb;
            std::vector<uint8_t> const proper = convert(frame, settings);
            settings.detail.interpolation = Interpolation::bilinear;
            std::vector<uint8_t> const fast = convert(frame, settings);
            // Without a matrix, 16-bit samples become 12-bit indices.
            int tolerance = 0;
            if (format.depth == Depth::bits16 and matrix == IDENTITY)
            {
                tolerance = 1;
            }
            for (std::size_t i = 0; i < fast.size(); ++i)
            {
                ASSERT_NEAR(fast[i], proper[i], tolerance) << std::hex << pixel_format << std::dec << " at " << i;
            }
        }
    }
}

TEST(Demosaic, line_padding_is_skipped)
{
    Format const format = *format_of(pfnc::BayerGR12Packed);
    std::vector<uint8_t> const lines = encode(mosaic(format, 4, 3, {1365, 2730, 4095}), 4, format.depth);
    std::vector<uint8_t> payload;
    for (std::size_t y = 0; y < 3; ++y)
    {
        payload.insert(payload.end(), lines.begin() + static_cast<std::ptrdiff_t>(6 * y), lines.begin() + static_cast<std::ptrdiff_t>(6 * y + 6));
        payload.insert(payload.end(), {0xFF, 0xFF});
    }
    std::vector<uint8_t> const out = convert(frame_of(payload, pfnc::BayerGR12Packed, 4, 3, 2));
    for (std::size_t i = 0; i < out.size(); i += 3)
    {
        EXPECT_EQ((Pixel{out[i], out[i + 1], out[i + 2]}), (Pixel{85, 170, 255}));
    }
}

TEST(Demosaic, weights_are_malvar_he_cutler)
{
    std::vector<uint8_t> payload(8 * 8, 100);
    payload[4 * 8 + 4] = 164;
    std::vector<uint8_t> const out = convert(frame_of(payload, pfnc::BayerRG8, 8, 8));
    EXPECT_EQ(pixel(out, 8, 4, 4), (Pixel{164, 132, 148}));
    EXPECT_EQ(pixel(out, 8, 5, 4), (Pixel{132, 100, 100}));
    EXPECT_EQ(pixel(out, 8, 4, 5), (Pixel{132, 100, 100}));
    EXPECT_EQ(pixel(out, 8, 5, 5), (Pixel{116, 100, 100}));
    EXPECT_EQ(pixel(out, 8, 6, 4), (Pixel{100, 92, 88}));
    EXPECT_EQ(pixel(out, 8, 4, 6), (Pixel{100, 92, 88}));
    EXPECT_EQ(pixel(out, 8, 1, 1), (Pixel{100, 100, 100}));
}

TEST(Demosaic, gbtf_leaves_less_colour_on_sharp_black_and_white_edges)
{
    constexpr uint32_t width = 32;
    constexpr uint32_t height = 24;
    auto colour = [&](Interpolation interpolation, auto white)
    {
        std::vector<uint8_t> payload(width * height);
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                uint8_t value = 20;
                if (white(x, y))
                {
                    value = 220;
                }
                payload[y * width + x] = value;
            }
        }
        Settings settings;
        settings.detail.interpolation = interpolation;
        std::vector<uint8_t> const out = convert(frame_of(payload, pfnc::BayerRG8, width, height), settings);
        int sum = 0;
        for (std::size_t i = 0; i < out.size(); i += 3)
        {
            sum += std::abs(out[i] - out[i + 1]) + std::abs(out[i + 2] - out[i + 1]);
        }
        return sum;
    };
    auto vertical = [](uint32_t x, uint32_t) { return x > 10; };
    auto horizontal = [](uint32_t, uint32_t y) { return y > 11; };
    auto slanted = [](uint32_t x, uint32_t y) { return 3 * x > y + 30; };
    for (Interpolation interpolation : {Interpolation::gbtf, Interpolation::mlri})
    {
        EXPECT_GT(colour(Interpolation::malvar, vertical), 1000);
        EXPECT_EQ(colour(interpolation, vertical), 0);
        EXPECT_EQ(colour(interpolation, horizontal), 0);
        EXPECT_LT(5 * colour(interpolation, slanted), 3 * colour(Interpolation::malvar, slanted));
    }
}

TEST(Demosaic, gbtf_mlri_follows_saturated_colour_edges)
{
    constexpr uint32_t width = 32;
    constexpr uint32_t height = 24;
    using Colour = std::array<int, 3>;
    auto error = [&](Interpolation interpolation, Colour inside, Colour outside, auto in)
    {
        std::vector<uint8_t> payload(width * height);
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                Colour colour = outside;
                if (in(x, y))
                {
                    colour = inside;
                }
                payload[y * width + x] = static_cast<uint8_t>(colour[(x & 1) + (y & 1)]);
            }
        }
        Settings settings;
        settings.detail.interpolation = interpolation;
        std::vector<uint8_t> const out = convert(frame_of(payload, pfnc::BayerRG8, width, height), settings);
        int sum = 0;
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                Colour truth = outside;
                if (in(x, y))
                {
                    truth = inside;
                }
                Pixel const p = pixel(out, width, x, y);
                sum += std::abs(p[0] - truth[0]) + std::abs(p[2] - truth[2]);
            }
        }
        return sum;
    };
    auto slanted = [](uint32_t x, uint32_t y) { return 3 * x > y + 30; };
    auto disc = [](uint32_t x, uint32_t y) { return (x - 16) * (x - 16) + (y - 12) * (y - 12) < 64; };
    // Green differs across these edges: it guides red and blue.
    Colour const red{200, 15, 10};
    Colour const green{15, 180, 20};
    Colour const blue{10, 20, 190};
    Colour const yellow{210, 190, 10};
    for (auto [inside, outside] : {std::pair{red, green}, std::pair{blue, yellow}})
    {
        for (auto in : {+slanted, +disc})
        {
            EXPECT_LT(2 * error(Interpolation::mlri, inside, outside, in), error(Interpolation::gbtf, inside, outside, in));
        }
    }
}

TEST(Demosaic, gbtf_mlri_follow_saturated_colours_across_intensity_edges)
{
    constexpr uint32_t width = 32;
    constexpr uint32_t height = 24;
    using Colour = std::array<int, 3>;
    auto disc = [](uint32_t x, uint32_t y) { return (x - 16) * (x - 16) + (y - 12) * (y - 12) < 64; };
    auto codes = [&](Settings const& settings, Colour inside, Colour outside, auto in)
    {
        std::vector<uint8_t> payload(width * height);
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                Colour colour = outside;
                if (in(x, y))
                {
                    colour = inside;
                }
                payload[y * width + x] = static_cast<uint8_t>(colour[(x & 1) + (y & 1)]);
            }
        }
        return convert(frame_of(payload, pfnc::BayerRG8, width, height), settings);
    };
    struct Case
    {
        Colour inside;
        Colour outside;
        int gbtf;
        int mlri;
    };
    // A saturated colour against a darker shade of it. Bounds lie halfway between the errors left by interpolation on
    // sRGB-encoded samples and on linear ones.
    for (Case const& c : {Case{{220, 12, 8}, {40, 2, 1}, 4058, 3028}, Case{{20, 200, 30}, {4, 30, 6}, 7925, 2183}})
    {
        for (Interpolation interpolation : {Interpolation::gbtf, Interpolation::mlri})
        {
            Settings settings;
            settings.curve = Curve::srgb;
            settings.detail.interpolation = interpolation;
            std::vector<uint8_t> const out = codes(settings, c.inside, c.outside, disc);
            Pixel const inside = pixel(codes(settings, c.inside, c.inside, disc), width, 0, 0);
            Pixel const outside = pixel(codes(settings, c.outside, c.outside, disc), width, 0, 0);
            int error = 0;
            for (uint32_t y = 0; y < height; ++y)
            {
                for (uint32_t x = 0; x < width; ++x)
                {
                    Pixel truth = outside;
                    if (disc(x, y))
                    {
                        truth = inside;
                    }
                    Pixel const p = pixel(out, width, x, y);
                    for (std::size_t k = 0; k < 3; ++k)
                    {
                        error += std::abs(p[k] - truth[k]);
                    }
                }
            }
            int bound = c.gbtf;
            if (interpolation == Interpolation::mlri)
            {
                bound = c.mlri;
            }
            EXPECT_LT(error, bound) << static_cast<int>(interpolation) << " " << c.inside[1];
        }
    }
}

TEST(Demosaic, gbtf_mlri_draw_thin_lines_without_dark_or_green_dots)
{
    // 32: no dark dots beside the yellow lines; 80: no green streak along the dark one.
    std::vector<uint8_t> payload = thin_lines();
    Frame const frame = frame_of(payload, pfnc::BayerRG8, THIN_LINES_WIDTH, THIN_LINES_HEIGHT);
    for (Interpolation interpolation : {Interpolation::gbtf, Interpolation::mlri})
    {
        Settings settings;
        settings.detail.interpolation = interpolation;
        std::vector<uint8_t> const out = convert(frame, settings);
        EXPECT_LT(darkest_on_thin_lines(out), 32.0) << static_cast<int>(interpolation);
        EXPECT_LT(greenest_on_thin_lines(out), 80) << static_cast<int>(interpolation);
    }
}

TEST(Demosaic, gbtf_row_ranges_stitch_into_the_whole_image)
{
    std::vector<uint8_t> payload = pattern(16 * 150);
    Frame const frame = frame_of(payload, pfnc::BayerGB8, 16, 150);
    for (Interpolation interpolation : {Interpolation::gbtf, Interpolation::mlri})
    {
        for (Detail detail : {Detail{}, Detail{.false_colour = FalseColour::median, .median_passes = MAX_MEDIAN_PASSES},
                              Detail{.false_colour = FalseColour::guided},
                              Detail{.false_colour = FalseColour::guided, .guided_window = GuidedWindow::three}})
        {
            for (bool reverse : {false, true})
            {
                Settings settings = variants()[1];
                settings.detail = detail;
                settings.detail.interpolation = interpolation;
                settings.reverse_y = reverse;
                std::vector<uint8_t> const whole = convert(frame, settings);
                Demosaic demosaic{16};
                Plan const plan{settings, Depth::bits8};
                std::vector<uint8_t> pieces(whole.size());
                for (auto [first, last] : {std::pair{0u, 1u}, std::pair{1u, 70u}, std::pair{70u, 150u}})
                {
                    ASSERT_TRUE(demosaic.convert(frame, plan, pieces, first, last));
                }
                EXPECT_EQ(pieces, whole) << static_cast<int>(interpolation) << " " << static_cast<int>(detail.false_colour) << " "
                                         << reverse;
            }
        }
    }
}

TEST(Demosaic, bilinear_interpolates_neighbours)
{
    std::vector<uint8_t> payload(8 * 8, 100);
    payload[4 * 8 + 4] = 164;
    Settings settings;
    settings.detail.interpolation = Interpolation::bilinear;
    std::vector<uint8_t> const out = convert(frame_of(payload, pfnc::BayerRG8, 8, 8), settings);
    EXPECT_EQ(pixel(out, 8, 4, 4), (Pixel{164, 100, 100}));
    EXPECT_EQ(pixel(out, 8, 5, 4), (Pixel{132, 100, 100}));
    EXPECT_EQ(pixel(out, 8, 4, 5), (Pixel{132, 100, 100}));
    EXPECT_EQ(pixel(out, 8, 5, 5), (Pixel{116, 100, 100}));
    EXPECT_EQ(pixel(out, 8, 6, 4), (Pixel{100, 100, 100}));
}

TEST(Demosaic, matrix_mixes_linear_values_and_saturates)
{
    for (uint32_t pixel_format : {pfnc::BayerRG8, pfnc::BayerGR8, pfnc::BayerGB8, pfnc::BayerBG8})
    {
        Format const format = *format_of(pixel_format);
        std::vector<uint8_t> payload = encode(mosaic(format, 8, 6, {160, 80, 40}), 8, format.depth);
        Frame const frame = frame_of(payload, pixel_format, 8, 6);
        for (Interpolation interpolation : {Interpolation::malvar, Interpolation::bilinear})
        {
            Settings settings;
            settings.detail.interpolation = interpolation;
            settings.matrix = {0.5f, 0.25f, 0.25f, 0.0f, 1.0f, 0.0f, 0.25f, 0.0f, 0.75f};
            EXPECT_EQ(pixel(convert(frame, settings), 8, 3, 2), (Pixel{110, 80, 70})) << std::hex << pixel_format;

            settings.matrix = {2.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, -1.0f, 0.0f, 1.0f};
            settings.pixel_format = pfnc::BGR8;
            EXPECT_EQ(pixel(convert(frame, settings), 8, 4, 3), (Pixel{0, 80, 255})) << std::hex << pixel_format;
        }
    }
}

TEST(Demosaic, a_coefficient_just_under_the_limit_keeps_its_sign)
{
    // BayerRG8 at 16: 256 linear, times 8 is 2048 of 4080, code 128.
    Format const format = *format_of(pfnc::BayerRG8);
    std::vector<uint8_t> payload = encode(mosaic(format, 8, 6, {16, 16, 16}), 8, format.depth);
    for (Interpolation interpolation : {Interpolation::malvar, Interpolation::bilinear})
    {
        Settings settings;
        settings.detail.interpolation = interpolation;
        settings.matrix[0] = std::nextafter(MAX_COEFFICIENT, 0.0f);
        EXPECT_EQ(pixel(convert(frame_of(payload, pfnc::BayerRG8, 8, 6), settings), 8, 3, 2), (Pixel{128, 16, 16}));
    }
}

TEST(Demosaic, gamma_lifts_the_mid_tones_on_its_grid)
{
    // BayerRG8 at 64: a quarter of full scale. A gamma of 2 gives its square root, half of full scale.
    Format const format = *format_of(pfnc::BayerRG8);
    std::vector<uint8_t> payload = encode(mosaic(format, 8, 6, {64, 64, 64}), 8, format.depth);
    Frame const frame = frame_of(payload, pfnc::BayerRG8, 8, 6);
    Settings settings;
    EXPECT_EQ(pixel(convert(frame, settings), 8, 3, 2), (Pixel{64, 64, 64}));
    settings.gamma = 2.0f;
    EXPECT_EQ(pixel(convert(frame, settings), 8, 3, 2), (Pixel{128, 128, 128}));
    settings.gamma = 1.99f; // the nearest grid point, 2
    EXPECT_EQ(pixel(convert(frame, settings), 8, 3, 2), (Pixel{128, 128, 128}));
    settings.gamma = 0.5f;
    EXPECT_EQ(pixel(convert(frame, settings), 8, 3, 2), (Pixel{16, 16, 16}));

    Demosaic demosaic{8};
    std::vector<uint8_t> out(8 * 6 * 3);
    for (float wrong : {0.45f, 2.1f, std::numeric_limits<float>::quiet_NaN()})
    {
        settings.gamma = wrong;
        EXPECT_EQ(error_of(demosaic.convert(frame, settings, out)), Errc::out_of_range) << wrong;
    }
}

TEST(Demosaic, black_offsets_subtract_per_colour_in_the_common_range)
{
    // BayerRG8 at 64 in every channel. Blue's black of 0.2 leaves it 13 of the 255 that black 0 keeps for the others.
    Format const format = *format_of(pfnc::BayerRG8);
    std::vector<uint8_t> payload = encode(mosaic(format, 8, 6, {64, 64, 64}), 8, format.depth);
    Frame const frame = frame_of(payload, pfnc::BayerRG8, 8, 6);
    Settings settings;
    settings.black_offsets = {0.0f, 0.0f, 0.2f};
    for (Interpolation interpolation : {Interpolation::bilinear, Interpolation::malvar, Interpolation::gbtf, Interpolation::mlri})
    {
        settings.detail.interpolation = interpolation;
        EXPECT_EQ(pixel(convert(frame, settings), 8, 3, 2), (Pixel{64, 64, 13})) << static_cast<int>(interpolation);
    }

    Demosaic demosaic{8};
    std::vector<uint8_t> out(8 * 6 * 3);
    for (std::array<float, 3> const wrong : {std::array{-0.1f, 0.0f, 0.0f}, std::array{0.0f, 1.0f, 0.0f}})
    {
        settings.black_offsets = wrong;
        EXPECT_EQ(error_of(demosaic.convert(frame, settings, out)), Errc::out_of_range);
    }
}

TEST(Demosaic, black_stays_black_at_the_largest_gain)
{
    Format const format = *format_of(pfnc::BayerGB16);
    for (auto [black, sample] : {std::pair{0.0f, uint16_t{0}}, std::pair{0.25f, uint16_t{16384}}})
    {
        std::vector<uint8_t> payload = encode(mosaic(format, 8, 6, {sample, sample, sample}), 8, format.depth);
        Settings settings;
        settings.detail.interpolation = Interpolation::bilinear;
        settings.black = black;
        settings.gains = {MAX_GAIN, MAX_GAIN, MAX_GAIN};
        EXPECT_EQ(pixel(convert(frame_of(payload, pfnc::BayerGB16, 8, 6), settings), 8, 3, 2), (Pixel{0, 0, 0})) << black;
    }
}

TEST(Demosaic, srgb_curve_encodes_linear_values)
{
    Format const format = *format_of(pfnc::BayerRG16);
    for (uint16_t sample : {0, 100, 1000, 11796, 32768, 65535})
    {
        std::vector<uint8_t> payload = encode(mosaic(format, 8, 6, {sample, sample, sample}), 8, format.depth);
        Settings settings;
        settings.curve = Curve::srgb;
        Pixel const out = pixel(convert(frame_of(payload, pfnc::BayerRG16, 8, 6), settings), 8, 3, 3);
        uint8_t const code = static_cast<uint8_t>(std::lround(srgb(sample / 65535.0) * 255.0));
        EXPECT_EQ(out, (Pixel{code, code, code})) << sample;
    }
}

TEST(Demosaic, srgb_shadows_do_not_band)
{
    // Each step of a 12-bit sample moves the code by at most one, from black up: no code is skipped.
    Format const format = *format_of(pfnc::BayerGB12);
    int previous = 0;
    for (uint16_t sample = 0; sample <= 128; ++sample)
    {
        std::vector<uint8_t> payload = encode(mosaic(format, 8, 6, {sample, sample, sample}), 8, format.depth);
        Settings settings;
        settings.curve = Curve::srgb;
        int const code = pixel(convert(frame_of(payload, pfnc::BayerGB12, 8, 6), settings), 8, 4, 2)[1];
        ASSERT_LE(code - previous, 1) << sample;
        ASSERT_GE(code, previous) << sample;
        previous = code;
    }
    // 12-bit samples land between steps of the 4080 levels the conversion keeps.
    EXPECT_NEAR(previous, srgb(128.0 / 4095.0) * 255.0, 1.0);
}

TEST(Demosaic, edges_mirror_the_image)
{
    // At the mirrored edges, each red site sees the same green sample on both sides.
    std::vector<uint8_t> payload(8 * 8, 100);
    payload[4 * 8 + 1] = 164;
    payload[1 * 8 + 4] = 164;
    std::vector<uint8_t> const out = convert(frame_of(payload, pfnc::BayerRG8, 8, 8));
    EXPECT_EQ(pixel(out, 8, 0, 4)[1], 132);
    EXPECT_EQ(pixel(out, 8, 4, 0)[1], 132);
}

TEST(Demosaic, black_white_and_gains_saturate)
{
    Format const format = *format_of(pfnc::BayerBG8);
    std::vector<uint8_t> payload = encode(mosaic(format, 6, 4, {30, 131, 200}), 6, format.depth);
    Settings settings;
    settings.black = 0.2f;
    settings.white = 0.6f;
    settings.gains = {1.0f, 1.0f, 0.5f};
    std::vector<uint8_t> const out = convert(frame_of(payload, pfnc::BayerBG8, 6, 4), settings);
    EXPECT_EQ(pixel(out, 6, 2, 2), (Pixel{0, 200, 128}));

    settings.gains = {1.0f, 2.0f, 1.0f};
    EXPECT_EQ(pixel(convert(frame_of(payload, pfnc::BayerBG8, 6, 4), settings), 6, 3, 1), (Pixel{0, 255, 255}));
}

TEST(Demosaic, row_ranges_stitch_into_the_whole_image)
{
    for (uint32_t pixel_format : {pfnc::BayerRG8, pfnc::BayerGB16, pfnc::BayerBG12Packed, pfnc::BayerGR10, pfnc::BayerRG10p})
    {
        Format const format = *format_of(pixel_format);
        std::vector<uint8_t> payload = pattern(line_bytes(format, 16) * 10);
        Frame const frame = frame_of(payload, pixel_format, 16, 10);
        for (int reverse = 0; reverse < 4 * static_cast<int>(variants().size()); ++reverse)
        {
            Settings settings = variants()[static_cast<std::size_t>(reverse / 4)];
            settings.reverse_x = (reverse & 1) != 0;
            settings.reverse_y = (reverse & 2) != 0;
            std::vector<uint8_t> const whole = convert(frame, settings);

            Demosaic demosaic{16};
            Plan const plan{settings, format.depth};
            std::vector<uint8_t> pieces(whole.size());
            for (auto [first, last] : {std::pair{0u, 1u}, std::pair{1u, 4u}, std::pair{4u, 4u}, std::pair{4u, 9u}, std::pair{9u, 10u}})
            {
                ASSERT_TRUE(demosaic.convert(frame, plan, pieces, first, last));
            }
            EXPECT_EQ(pieces, whole) << std::hex << pixel_format << std::dec << " reverse " << reverse;
        }
    }
}

TEST(Demosaic, reverse_flips_the_image)
{
    std::vector<uint8_t> payload = pattern(10 * 6);
    Frame const frame = frame_of(payload, pfnc::BayerGR8, 10, 6);
    for (Settings settings : variants())
    {
        std::vector<uint8_t> const upright = convert(frame, settings);
        settings.reverse_x = true;
        std::vector<uint8_t> const mirrored = convert(frame, settings);
        settings.reverse_x = false;
        settings.reverse_y = true;
        std::vector<uint8_t> const flipped = convert(frame, settings);
        for (uint32_t y = 0; y < 6; ++y)
        {
            for (uint32_t x = 0; x < 10; ++x)
            {
                EXPECT_EQ(pixel(mirrored, 10, x, y), pixel(upright, 10, 9 - x, y));
                EXPECT_EQ(pixel(flipped, 10, x, y), pixel(upright, 10, x, 5 - y));
            }
        }
    }
}

TEST(Demosaic, bgr_swaps_red_and_blue)
{
    std::vector<uint8_t> payload = pattern(8 * 6);
    Frame const frame = frame_of(payload, pfnc::BayerBG8, 8, 6);
    for (Settings settings : variants())
    {
        std::vector<uint8_t> const rgb = convert(frame, settings);
        settings.pixel_format = pfnc::BGR8;
        std::vector<uint8_t> const bgr = convert(frame, settings);
        for (std::size_t i = 0; i < rgb.size(); i += 3)
        {
            EXPECT_EQ((Pixel{bgr[i], bgr[i + 1], bgr[i + 2]}), (Pixel{rgb[i + 2], rgb[i + 1], rgb[i]}));
        }
    }
}

TEST(Demosaic, refuses_what_it_cannot_convert)
{
    Demosaic demosaic{8};
    Plan const plan{{}, Depth::bits8};
    std::vector<uint8_t> out(8 * 8 * 3);
    std::vector<uint8_t> payload(10 * 8 * 2);
    auto attempt = [&](uint32_t pixel_format, uint32_t width, uint32_t height)
    {
        return error_of(demosaic.convert(frame_of(payload, pixel_format, width, height), plan, out, 0, 0));
    };
    EXPECT_EQ(attempt(pfnc::BayerRG8, 8, 8), std::error_code{});
    EXPECT_EQ(attempt(pfnc::Mono8, 8, 8), Errc::not_implemented);
    EXPECT_EQ(attempt(pfnc::RGB8, 4, 4), std::error_code{});
    EXPECT_EQ(attempt(pfnc::RGB8, 3, 4), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::YUV422_8, 3, 4), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::BayerRG8, 7, 8), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::BayerRG10p, 6, 8), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::BayerRG8, 2, 8), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::BayerRG8, 8, 2), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::BayerRG8, 10, 8), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::BayerRG16, 8, 11), Errc::out_of_range);
    EXPECT_EQ(error_of(demosaic.convert(frame_of(payload, pfnc::BayerRG8, 8, 8), plan, std::span{out}.first(8 * 8 * 3 - 1), 0, 0)),
              Errc::out_of_range);
    for (uint8_t passes : {uint8_t{0}, uint8_t{MAX_MEDIAN_PASSES + 1}})
    {
        Settings filtered;
        filtered.detail = {.false_colour = FalseColour::median, .median_passes = passes};
        EXPECT_EQ(error_of(demosaic.convert(frame_of(payload, pfnc::BayerRG8, 8, 8), Plan{filtered, Depth::bits8}, out, 0, 0)),
                  Errc::out_of_range);
        filtered.detail.false_colour = FalseColour::guided;
        EXPECT_EQ(error_of(demosaic.convert(frame_of(payload, pfnc::BayerRG8, 8, 8), Plan{filtered, Depth::bits8}, out, 0, 0)),
                  std::error_code{});
    }
    for (Interpolation interpolation : {Interpolation::directional, Interpolation::malvar_quad})
    {
        Settings walked;
        walked.detail.interpolation = interpolation;
        walked.pixel_format = pfnc::YCbCr601_422_8;
        EXPECT_EQ(error_of(demosaic.convert(frame_of(payload, pfnc::BayerRG12p, 8, 8), Plan{walked, Depth::packed12p}, out, 0, 0)),
                  Errc::not_implemented);
    }
}

namespace
{
    // The sum of |R - G| and |B - G| over the output, in codes.
    int chroma(std::vector<uint8_t> const& out)
    {
        int sum = 0;
        for (std::size_t i = 0; i < out.size(); i += 3)
        {
            sum += std::abs(out[i] - out[i + 1]) + std::abs(out[i + 2] - out[i + 1]);
        }
        return sum;
    }
}

TEST(Demosaic, false_colour_filters_remove_the_colour_of_grey_lines)
{
    // Black slanted lines on white, grey on the sensor: linear interpolations colour them.
    constexpr uint32_t size = 24;
    std::vector<uint8_t> payload(size * size, 220);
    for (uint32_t y = 0; y < size; ++y)
    {
        for (uint32_t x = 0; x < size; ++x)
        {
            if ((x + 2 * y) % 7 < 3)
            {
                payload[y * size + x] = 20;
            }
        }
    }
    Frame const frame = frame_of(payload, pfnc::BayerBG8, size, size);
    for (Interpolation interpolation : {Interpolation::bilinear, Interpolation::malvar, Interpolation::gbtf, Interpolation::mlri})
    {
        Settings settings;
        settings.detail.interpolation = interpolation;
        int const interpolated = chroma(convert(frame, settings));
        settings.detail.false_colour = FalseColour::guided;
        // Bilinear's error on these lines is no linear function of green within a window.
        int limit = interpolated / 2;
        if (interpolation == Interpolation::bilinear)
        {
            limit = interpolated * 3 / 4;
        }
        int const five = chroma(convert(frame, settings));
        EXPECT_LT(five, limit) << static_cast<int>(interpolation);
        settings.detail.guided_window = GuidedWindow::three;
        int const three = chroma(convert(frame, settings));
        EXPECT_LT(three, interpolated) << static_cast<int>(interpolation);
        EXPECT_NE(three, five) << static_cast<int>(interpolation);
        settings.detail.guided_window = GuidedWindow::five;
        if (interpolation == Interpolation::gbtf or interpolation == Interpolation::mlri)
        {
            continue;
        }
        settings.detail.false_colour = FalseColour::median;
        int previous = interpolated;
        for (uint8_t passes = 1; passes <= MAX_MEDIAN_PASSES; ++passes)
        {
            settings.detail.median_passes = passes;
            int const filtered = chroma(convert(frame, settings));
            EXPECT_LT(filtered, previous) << static_cast<int>(interpolation) << " " << static_cast<int>(passes);
            previous = filtered;
        }
        settings.detail.median_passes = 2;
        EXPECT_LT(chroma(convert(frame, settings)), interpolated / 2) << static_cast<int>(interpolation);
    }
}

TEST(Demosaic, false_colour_filters_keep_flat_colours_and_wide_coloured_areas)
{
    Format const format = *format_of(pfnc::BayerGR8);
    std::vector<uint16_t> samples = mosaic(format, 32, 12, {200, 60, 30});
    std::vector<uint16_t> const blue = mosaic(format, 32, 12, {30, 60, 200});
    for (std::size_t y = 0; y < 12; ++y)
    {
        std::ptrdiff_t const half = static_cast<std::ptrdiff_t>(32 * y + 16);
        std::copy_n(blue.begin() + half, 16, samples.begin() + half);
    }
    std::vector<uint8_t> payload = encode(samples, 32, format.depth);
    std::vector<uint8_t> small = encode(mosaic(format, 4, 3, {200, 60, 30}), 4, format.depth);
    for (Detail detail : {Detail{.false_colour = FalseColour::median, .median_passes = MAX_MEDIAN_PASSES},
                          Detail{.false_colour = FalseColour::guided},
                          Detail{.false_colour = FalseColour::guided, .guided_window = GuidedWindow::three}})
    {
        for (Interpolation interpolation : {Interpolation::bilinear, Interpolation::malvar, Interpolation::gbtf, Interpolation::mlri})
        {
            SCOPED_TRACE(std::format("{} {} {}", static_cast<int>(interpolation), static_cast<int>(detail.false_colour),
                                     static_cast<int>(detail.guided_window)));
            Settings settings;
            settings.detail = detail;
            settings.detail.interpolation = interpolation;
            std::vector<uint8_t> const out = convert(frame_of(payload, pfnc::BayerGR8, 32, 12), settings);
            for (uint32_t y = 0; y < 12; ++y)
            {
                for (uint32_t x = 0; x < 8; ++x)
                {
                    EXPECT_EQ(pixel(out, 32, x, y), (Pixel{200, 60, 30})) << x << " " << y;
                    EXPECT_EQ(pixel(out, 32, 31 - x, y), (Pixel{30, 60, 200})) << x << " " << y;
                }
            }

            // The smallest image, where filters mirror past the opposite edge.
            std::vector<uint8_t> const flat_out = convert(frame_of(small, pfnc::BayerGR8, 4, 3), settings);
            for (std::size_t i = 0; i < flat_out.size(); i += 3)
            {
                EXPECT_EQ((Pixel{flat_out[i], flat_out[i + 1], flat_out[i + 2]}), (Pixel{200, 60, 30}));
            }
        }
    }
}

TEST(Demosaic, guided_filter_keeps_thin_coloured_lines)
{
    // One-pixel red lines on grey, on columns with red samples.
    Format const format = *format_of(pfnc::BayerRG8);
    constexpr uint32_t size = 36;
    std::vector<uint16_t> samples = mosaic(format, size, size, {90, 90, 90});
    std::vector<uint16_t> const red = mosaic(format, size, size, {200, 40, 40});
    for (std::size_t i = 0; i < samples.size(); ++i)
    {
        if (i % size % 6 == 2)
        {
            samples[i] = red[i];
        }
    }
    std::vector<uint8_t> payload = encode(samples, size, format.depth);
    Frame const frame = frame_of(payload, pfnc::BayerRG8, size, size);
    // R - G along the lines.
    auto redness = [&](Settings const& settings)
    {
        std::vector<uint8_t> const out = convert(frame, settings);
        int sum = 0;
        for (uint32_t y = 4; y < size - 4; ++y)
        {
            for (uint32_t x = 8; x < size - 4; x += 6)
            {
                Pixel const p = pixel(out, size, x, y);
                sum += p[0] - p[1];
            }
        }
        return sum;
    };
    for (Interpolation interpolation : {Interpolation::bilinear, Interpolation::malvar, Interpolation::gbtf, Interpolation::mlri})
    {
        Settings settings;
        settings.detail.interpolation = interpolation;
        int const interpolated = redness(settings);
        settings.detail.false_colour = FalseColour::guided;
        int const guided = redness(settings);
        settings.detail.guided_window = GuidedWindow::three;
        int const three = redness(settings);
        settings.detail.false_colour = FalseColour::median;
        int const median = redness(settings);
        EXPECT_GT(guided, median) << static_cast<int>(interpolation);
        EXPECT_GT(guided, interpolated / 2) << static_cast<int>(interpolation);
        EXPECT_GT(three, median) << static_cast<int>(interpolation);
        EXPECT_GT(three, interpolated / 2) << static_cast<int>(interpolation);
    }
}

namespace
{
    // BT.601 limited-range Cb and Cr of full-range R'G'B' codes, less 128.
    std::array<double, 2> chroma_of(Pixel const& rgb)
    {
        double const scale = 224.0 / 255.0;
        return {scale * (-0.168736 * rgb[0] - 0.331264 * rgb[1] + 0.5 * rgb[2]),
                scale * (0.5 * rgb[0] - 0.418688 * rgb[1] - 0.081312 * rgb[2])};
    }

    // The sum of |Cb - 128| and |Cr - 128| over a 4:2:2 image.
    int chroma_422(std::vector<uint8_t> const& out)
    {
        int sum = 0;
        for (std::size_t i = 1; i < out.size(); i += 2)
        {
            sum += std::abs(out[i] - 128);
        }
        return sum;
    }
}

TEST(Demosaic, quad_gives_each_quad_the_filtered_chroma_of_the_quads_around)
{
    for (auto [width, height] : {std::pair{4u, 4u}, std::pair{6u, 5u}, std::pair{18u, 11u}})
    {
        std::vector<uint8_t> payload = pattern(std::size_t{width} * height);
        Frame const frame = frame_of(payload, pfnc::BayerRG8, width, height);
        Interpolation const interpolation = Interpolation::gbtf;
        for (int reverse = 0; reverse < 4; ++reverse)
        {
            SCOPED_TRACE(std::format("{}x{} {} {}", width, height, static_cast<int>(interpolation), reverse));
            Settings rgb;
            rgb.matrix = {1.6f, -0.4f, -0.2f, -0.3f, 1.5f, -0.2f, -0.1f, -0.5f, 1.6f};
            rgb.curve = Curve::srgb;
            rgb.detail.interpolation = interpolation;
            rgb.reverse_x = (reverse & 1) != 0;
            rgb.reverse_y = (reverse & 2) != 0;
            Settings plain = rgb;
            plain.pixel_format = pfnc::YCbCr601_422_8;
            Settings quad = plain;
            quad.detail.false_colour = FalseColour::quad;
            std::vector<uint8_t> const codes = convert(frame, rgb);
            std::vector<uint8_t> const unfiltered = convert(frame, plain);
            std::vector<uint8_t> const out = convert(frame, quad);
            ASSERT_EQ(out.size(), unfiltered.size());
            for (std::size_t i = 0; i < out.size(); i += 2)
            {
                ASSERT_EQ(out[i], unfiltered[i]) << i;
            }
            int const quads = static_cast<int>(width / 2);
            auto mirrored = [&](int q)
            {
                int const period = 2 * (quads - 1);
                q = std::abs(q) % period;
                if (q >= quads)
                {
                    q = period - q;
                }
                return q;
            };
            for (uint32_t top = 0; top < height; top += 2)
            {
                uint32_t const bottom = std::min(top + 1, height - 1);
                std::vector<std::array<double, 2>> raw;
                for (int q = 0; q < quads; ++q)
                {
                    std::array<double, 2> sum{};
                    for (uint32_t y : {top, bottom})
                    {
                        for (uint32_t x : {2u * q, 2u * q + 1})
                        {
                            std::array<double, 2> const c = chroma_of(pixel(codes, width, x, y));
                            sum[0] += c[0] / 4;
                            sum[1] += c[1] / 4;
                        }
                    }
                    raw.push_back(sum);
                }
                for (int q = 0; q < quads; ++q)
                {
                    for (std::size_t c = 0; c < 2; ++c)
                    {
                        auto median = [&](int at)
                        {
                            std::array<double, 3> v{raw[mirrored(at - 1)][c], raw[mirrored(at)][c], raw[mirrored(at + 1)][c]};
                            std::ranges::sort(v);
                            return v[1];
                        };
                        double const expected = 128.0 + (median(q - 1) + 2 * median(q) + median(q + 1)) / 4;
                        for (uint32_t y : {top, bottom})
                        {
                            int const got = out[(std::size_t{y} * width + 2 * q) * 2 + 1 + 2 * c];
                            EXPECT_NEAR(got, expected, 1.0) << q << " " << y << " " << c;
                        }
                    }
                }
            }
        }
    }
}

TEST(Demosaic, quad_removes_the_colour_of_grey_lines)
{
    constexpr uint32_t size = 24;
    std::vector<uint8_t> payload(size * size, 220);
    for (uint32_t y = 0; y < size; ++y)
    {
        for (uint32_t x = 0; x < size; ++x)
        {
            if ((x + 2 * y) % 7 < 3)
            {
                payload[y * size + x] = 20;
            }
        }
    }
    Frame const frame = frame_of(payload, pfnc::BayerBG8, size, size);
    Interpolation const interpolation = Interpolation::gbtf;
    Settings settings;
    settings.pixel_format = pfnc::YCbCr601_422_8;
    settings.detail.interpolation = interpolation;
    int const interpolated = chroma_422(convert(frame, settings));
    settings.detail.false_colour = FalseColour::quad;
    EXPECT_LT(chroma_422(convert(frame, settings)), interpolated * 2 / 3) << static_cast<int>(interpolation);
}

TEST(Demosaic, quad_needs_gbtf_and_4_2_2_output)
{
    std::vector<uint8_t> payload = pattern(8 * 6);
    Frame const frame = frame_of(payload, pfnc::BayerGB8, 8, 6);
    Demosaic demosaic{8};
    std::vector<uint8_t> out(8 * 6 * 3);
    Settings settings;
    settings.detail = {.interpolation = Interpolation::gbtf, .false_colour = FalseColour::quad};
    for (uint32_t pixel_format : {pfnc::RGB8, pfnc::BGR8, pfnc::YCbCr601_420_8_YY_CbCr_Semiplanar})
    {
        settings.pixel_format = pixel_format;
        EXPECT_EQ(error_of(demosaic.convert(frame, settings, out)), Errc::not_implemented) << std::hex << pixel_format;
    }
    for (uint32_t pixel_format : {pfnc::YCbCr422_8, pfnc::YCbCr601_422_8, pfnc::YCbCr709_422_8})
    {
        settings.pixel_format = pixel_format;
        EXPECT_TRUE(demosaic.convert(frame, settings, out)) << std::hex << pixel_format;
    }
    settings.pixel_format = pfnc::YCbCr601_422_8;
    for (Interpolation interpolation : {Interpolation::bilinear, Interpolation::malvar, Interpolation::mlri,
                                        Interpolation::directional, Interpolation::malvar_quad})
    {
        settings.detail.interpolation = interpolation;
        EXPECT_EQ(error_of(demosaic.convert(frame, settings, out)), Errc::not_implemented) << static_cast<int>(interpolation);
    }
}

TEST(Demosaic, quad_row_ranges_stitch_into_the_whole_image)
{
    for (uint32_t height : {150u, 151u})
    {
        std::vector<uint8_t> payload = pattern(16 * height);
        Frame const frame = frame_of(payload, pfnc::BayerGB8, 16, height);
        Interpolation const interpolation = Interpolation::gbtf;
        for (bool reverse : {false, true})
        {
            Settings settings;
            settings.pixel_format = pfnc::YCbCr709_422_8;
            settings.detail = {.interpolation = interpolation, .false_colour = FalseColour::quad};
            settings.reverse_y = reverse;
            std::vector<uint8_t> const whole = convert(frame, settings);
            Demosaic demosaic{16};
            Plan const plan{settings, Depth::bits8};
            std::vector<uint8_t> pieces(whole.size());
            for (auto [first, last] : {std::pair{0u, 2u}, std::pair{2u, 70u}, std::pair{70u, height}})
            {
                ASSERT_TRUE(demosaic.convert(frame, plan, pieces, first, last));
            }
            EXPECT_EQ(pieces, whole) << height << " " << static_cast<int>(interpolation) << " " << reverse;
        }
    }
}

TEST(Demosaic, presets_set_every_knob)
{
    EXPECT_EQ(detail_of(Quality::fast), (Detail{.interpolation = Interpolation::bilinear, .fast_idct = true}));
    EXPECT_EQ(detail_of(Quality::balanced), Detail{});
    EXPECT_EQ(detail_of(Quality::high), Detail{.interpolation = Interpolation::gbtf});
    EXPECT_EQ(Settings{}.detail, detail_of(Quality::balanced));
}

TEST(Demosaic, yuv_422_converts_in_its_range)
{
    struct Case
    {
        uint32_t pixel_format;
        std::array<uint8_t, 9> line; // Y0 Cb Y1 Cr
    };
    for (Case const& c : {Case{pfnc::YCbCr422_8, {0, 128, 255, 128, 76, 85, 76, 255, 0xFF}},
                          Case{pfnc::YUV422_8, {0, 128, 255, 128, 76, 85, 76, 255, 0xFF}},
                          Case{pfnc::YCbCr601_422_8, {16, 128, 235, 128, 81, 90, 81, 240, 0xFF}}})
    {
        std::vector<uint8_t> payload(c.line.begin(), c.line.end());
        payload.insert(payload.end(), c.line.begin(), c.line.end());
        Frame const frame = frame_of(payload, c.pixel_format, 4, 2, 1);
        std::vector<uint8_t> const rgb = convert(frame);
        EXPECT_EQ(pixel(rgb, 4, 0, 1), (Pixel{0, 0, 0})) << std::hex << c.pixel_format;
        EXPECT_EQ(pixel(rgb, 4, 1, 1), (Pixel{255, 255, 255}));
        EXPECT_EQ(pixel(rgb, 4, 2, 0), (Pixel{254, 0, 0}));
        EXPECT_EQ(pixel(rgb, 4, 3, 0), (Pixel{254, 0, 0}));

        Settings settings;
        settings.black = 0.5f;
        settings.gains = {2.0f, 2.0f, 2.0f};
        settings.curve = Curve::srgb;
        settings.pixel_format = pfnc::BGR8;
        settings.reverse_x = true;
        settings.reverse_y = true;
        Demosaic demosaic{4};
        Plan const plan{settings, Depth::bits8};
        std::vector<uint8_t> flipped(4 * 2 * 3);
        ASSERT_TRUE(demosaic.convert(frame, plan, flipped, 0, 1));
        ASSERT_TRUE(demosaic.convert(frame, plan, flipped, 1, 2));
        EXPECT_EQ(pixel(flipped, 4, 3, 0), (Pixel{0, 0, 0}));
        EXPECT_EQ(pixel(flipped, 4, 2, 0), (Pixel{255, 255, 255}));
        EXPECT_EQ(pixel(flipped, 4, 0, 1), (Pixel{0, 0, 254}));
    }

    std::vector<uint8_t> yuyv = pattern(8 * 3);
    std::vector<uint8_t> uyvy;
    for (std::size_t i = 0; i < yuyv.size(); i += 2)
    {
        uyvy.insert(uyvy.end(), {yuyv[i + 1], yuyv[i]});
    }
    EXPECT_EQ(convert(frame_of(uyvy, pfnc::YUV422_8_UYVY, 4, 3)), convert(frame_of(yuyv, pfnc::YUV422_8, 4, 3)));
    EXPECT_EQ(convert(frame_of(uyvy, pfnc::YCbCr601_422_8_CbYCrY, 4, 3)), convert(frame_of(yuyv, pfnc::YCbCr601_422_8, 4, 3)));
}

namespace
{
    using Ycbcr = std::array<uint8_t, 3>;

    std::vector<uint8_t> flat(Pixel rgb, uint32_t width, uint32_t height)
    {
        std::vector<uint8_t> image;
        for (uint32_t i = 0; i < width * height; ++i)
        {
            image.insert(image.end(), rgb.begin(), rgb.end());
        }
        return image;
    }

    Ycbcr ycbcr(std::vector<uint8_t> const& out, uint32_t pixel_format, uint32_t width, uint32_t height, uint32_t x, uint32_t y)
    {
        if (out.size() == std::size_t{width} * height * 2)
        {
            std::size_t const pair = (std::size_t{y} * width + x / 2 * 2) * 2;
            return {out[pair + x % 2 * 2], out[pair + 1], out[pair + 3]};
        }
        std::size_t const chroma = std::size_t{width} * height + y / 2 * width + x / 2 * 2;
        EXPECT_EQ(out.size(), std::size_t{width} * height * 3 / 2) << std::hex << pixel_format;
        return {out[std::size_t{y} * width + x], out[chroma], out[chroma + 1]};
    }
}

TEST(Demosaic, ycbcr_encodes_black_white_and_primaries)
{
    struct Case
    {
        Pixel rgb;
        std::array<Ycbcr, 3> encoded; // JFIF, BT.601, BT.709
    };
    for (Case const& c : {Case{{0, 0, 0}, {Ycbcr{0, 128, 128}, Ycbcr{16, 128, 128}, Ycbcr{16, 128, 128}}},
                          Case{{255, 255, 255}, {Ycbcr{255, 128, 128}, Ycbcr{235, 128, 128}, Ycbcr{235, 128, 128}}},
                          Case{{255, 0, 0}, {Ycbcr{76, 85, 255}, Ycbcr{81, 90, 240}, Ycbcr{63, 102, 240}}},
                          Case{{0, 255, 0}, {Ycbcr{150, 44, 21}, Ycbcr{145, 54, 34}, Ycbcr{173, 42, 26}}},
                          Case{{0, 0, 255}, {Ycbcr{29, 255, 107}, Ycbcr{41, 240, 110}, Ycbcr{32, 240, 118}}}})
    {
        std::vector<uint8_t> payload = flat(c.rgb, 4, 2);
        for (std::size_t i = 0; i < YCBCR.size(); ++i)
        {
            Settings settings;
            settings.pixel_format = YCBCR[i];
            std::vector<uint8_t> const out = convert(frame_of(payload, pfnc::RGB8, 4, 2), settings);
            for (uint32_t y = 0; y < 2; ++y)
            {
                for (uint32_t x = 0; x < 4; ++x)
                {
                    EXPECT_EQ(ycbcr(out, YCBCR[i], 4, 2, x, y), c.encoded[i % 3]) << std::hex << YCBCR[i] << std::dec << " "
                                                                                  << int{c.rgb[0]} << "," << int{c.rgb[1]} << ","
                                                                                  << int{c.rgb[2]};
                }
            }
        }
    }
}

TEST(Demosaic, chroma_is_the_mean_of_the_pixels_sharing_it)
{
    // 4:2:2 averages chroma within each row. 4:2:0 averages all four pixels.
    std::vector<uint8_t> payload{255, 0, 0, 0, 0, 255, 255, 0, 0, 0, 0, 0};
    Settings settings;
    settings.pixel_format = pfnc::YCbCr422_8;
    EXPECT_EQ(convert(frame_of(payload, pfnc::RGB8, 2, 2), settings), (std::vector<uint8_t>{76, 170, 29, 181, 76, 106, 0, 192}));
    settings.pixel_format = pfnc::YCbCr420_8_YY_CbCr_Semiplanar;
    EXPECT_EQ(convert(frame_of(payload, pfnc::RGB8, 2, 2), settings), (std::vector<uint8_t>{76, 29, 76, 0, 138, 187}));
}

TEST(Demosaic, ycbcr_is_the_encoding_of_the_rgb_codes)
{
    std::vector<std::pair<uint32_t, Settings>> inputs;
    for (uint32_t pixel_format : {pfnc::BayerRG8, pfnc::BayerGB12p, pfnc::BayerBG12Packed})
    {
        for (Settings const& settings : variants())
        {
            inputs.emplace_back(pixel_format, settings);
        }
    }
    Settings tuned = variants()[1];
    tuned.black = 0.05f;
    tuned.gains = {1.5f, 1.0f, 2.0f};
    for (uint32_t pixel_format : {pfnc::RGB8, pfnc::BGR8, pfnc::YUV422_8, pfnc::YCbCr422_8, pfnc::YCbCr601_422_8})
    {
        inputs.emplace_back(pixel_format, tuned);
    }
    for (auto& [pixel_format, base] : inputs)
    {
        Format const format = *format_of(pixel_format);
        std::vector<uint8_t> payload = pattern(line_bytes(format, 12) * 8);
        Frame const frame = frame_of(payload, pixel_format, 12, 8);
        for (int flips = 0; flips < 4; ++flips)
        {
            Settings settings = base;
            settings.reverse_x = (flips & 1) != 0;
            settings.reverse_y = (flips & 2) != 0;
            std::vector<uint8_t> rgb = convert(frame, settings);
            for (uint32_t output : YCBCR)
            {
                settings.pixel_format = output;
                Settings encoding;
                encoding.pixel_format = output;
                EXPECT_EQ(convert(frame, settings), convert(frame_of(rgb, pfnc::RGB8, 12, 8), encoding))
                    << std::hex << pixel_format << " to " << output << std::dec << " flips " << flips;
            }
        }
    }
}

TEST(Demosaic, rgb_frames_take_the_colour_settings_of_a_flat_bayer_area)
{
    Format const format = *format_of(pfnc::BayerGR8);
    for (Pixel const rgb : {Pixel{10, 120, 250}, Pixel{200, 3, 77}})
    {
        std::vector<uint8_t> bayer = encode(mosaic(format, 8, 6, {rgb[0], rgb[1], rgb[2]}), 8, format.depth);
        std::vector<uint8_t> image = flat(rgb, 8, 6);
        std::vector<uint8_t> reversed = flat({rgb[2], rgb[1], rgb[0]}, 8, 6);
        for (Settings settings : variants())
        {
            settings.detail.interpolation = Interpolation::malvar;
            settings.black = 0.02f;
            settings.white = 0.9f;
            settings.gains = {1.2f, 0.9f, 1.7f};
            std::vector<uint8_t> const expected = convert(frame_of(bayer, pfnc::BayerGR8, 8, 6), settings);
            EXPECT_EQ(convert(frame_of(image, pfnc::RGB8, 8, 6), settings), expected);
            EXPECT_EQ(convert(frame_of(reversed, pfnc::BGR8, 8, 6), settings), expected);
            settings.detail.interpolation = Interpolation::bilinear;
            EXPECT_EQ(convert(frame_of(image, pfnc::RGB8, 8, 6), settings), expected);
        }
    }
}

TEST(Demosaic, ycbcr_row_ranges_stitch_into_the_whole_image)
{
    std::vector<uint8_t> payload = pattern(12 * 8);
    Frame const frame = frame_of(payload, pfnc::BayerGB8, 12, 8);
    for (uint32_t output : YCBCR)
    {
        Settings settings = variants()[1];
        settings.reverse_y = true;
        settings.pixel_format = output;
        std::vector<uint8_t> const whole = convert(frame, settings);
        Demosaic demosaic{12};
        Plan const plan{settings, Depth::bits8};
        std::vector<uint8_t> pieces(whole.size());
        for (auto [first, last] : {std::pair{0u, 2u}, std::pair{2u, 2u}, std::pair{2u, 6u}, std::pair{6u, 8u}})
        {
            ASSERT_TRUE(demosaic.convert(frame, plan, pieces, first, last));
        }
        EXPECT_EQ(pieces, whole) << std::hex << output;
    }
}

TEST(Demosaic, ycbcr_refuses_what_its_layout_cannot_hold)
{
    EXPECT_EQ(*image_bytes(pfnc::RGB8, 3, 3), 27u);
    EXPECT_EQ(*image_bytes(pfnc::BGR8, 3, 3), 27u);
    EXPECT_EQ(*image_bytes(pfnc::YCbCr709_422_8, 4, 3), 24u);
    EXPECT_EQ(*image_bytes(pfnc::YCbCr601_420_8_YY_CbCr_Semiplanar, 4, 6), 36u);
    EXPECT_EQ(error_of(image_bytes(pfnc::YCbCr422_8, 3, 2)), Errc::out_of_range);
    EXPECT_EQ(error_of(image_bytes(pfnc::YCbCr420_8_YY_CbCr_Semiplanar, 4, 3)), Errc::out_of_range);
    EXPECT_EQ(error_of(image_bytes(pfnc::YCbCr420_8_YY_CbCr_Semiplanar, 3, 4)), Errc::out_of_range);
    EXPECT_EQ(error_of(image_bytes(pfnc::RGB8, UINT32_MAX, UINT32_MAX)), Errc::out_of_range);
    EXPECT_EQ(error_of(image_bytes(pfnc::YCbCr420_8_YY_CbCr_Semiplanar, 0xFFFF'FFFE, 0xFFFF'FFFE)), Errc::out_of_range);
    EXPECT_EQ(error_of(image_bytes(pfnc::Mono8, 4, 4)), Errc::not_implemented);

    Demosaic demosaic{8};
    std::vector<uint8_t> payload(16 * 8 * 3);
    std::vector<uint8_t> out(16 * 8 * 3);
    auto attempt = [&](uint32_t input, uint32_t output, uint32_t width, uint32_t height, std::size_t size)
    {
        Settings settings;
        settings.pixel_format = output;
        return error_of(demosaic.convert(frame_of(payload, input, width, height), settings, std::span{out}.first(size)));
    };
    EXPECT_EQ(attempt(pfnc::BayerRG8, pfnc::YCbCr420_8_YY_CbCr_Semiplanar, 8, 4, 48), std::error_code{});
    EXPECT_EQ(attempt(pfnc::BayerRG8, pfnc::YCbCr420_8_YY_CbCr_Semiplanar, 8, 4, 47), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::BayerRG8, pfnc::YCbCr420_8_YY_CbCr_Semiplanar, 8, 5, 60), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::RGB8, pfnc::YCbCr422_8, 8, 3, 48), std::error_code{});
    EXPECT_EQ(attempt(pfnc::RGB8, pfnc::YCbCr422_8, 7, 3, 42), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::RGB8, pfnc::YCbCr422_8, 10, 3, 60), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::RGB8, pfnc::RGB8, 10, 3, 90), std::error_code{});
    EXPECT_EQ(attempt(pfnc::RGB8, pfnc::Mono8, 8, 3, 72), Errc::not_implemented);
}
