#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include <unistd.h>

#include "kickcam/PixelFormat.h"
#include "kickcam/processing/Demosaic.h"
#include "kickcam/processing/Format.h"
#include "kickcam/processing/VulkanDemosaic.h"
#include "common/Surface.h"
#include "common/helpers.h"
#include "processing/Scaling.h"

using namespace kickcam;
using namespace kickcam::processing;

namespace
{
    constexpr uint32_t WIDTH = 38;
    constexpr uint32_t HEIGHT = 21;

    // RADV (Mesa 26.2) keeps global allocations. Keep one instance until exit so LeakSanitizer can still reach them.
    result<VulkanDemosaic>* resident = nullptr;

    std::vector<VulkanDemosaic> open_devices(uint32_t max_width, uint32_t max_height)
    {
        if (resident == nullptr)
        {
            resident = new result<VulkanDemosaic>(VulkanDemosaic::create(4, 3));
        }

        std::vector<VulkanDemosaic> demosaics;
        auto names = VulkanDemosaic::devices();
        if (not names)
        {
            EXPECT_EQ(names.error(), Errc::not_available);
            return demosaics;
        }
        for (std::size_t i = 0; i < names->size(); ++i)
        {
            auto demosaic = VulkanDemosaic::create(max_width, max_height, i);
            if (not demosaic)
            {
                EXPECT_EQ(demosaic.error(), Errc::not_available) << (*names)[i];
                continue;
            }
            demosaics.push_back(std::move(*demosaic));
        }
        return demosaics;
    }

    std::vector<uint8_t> on_cpu(Frame const& frame, Settings const& settings)
    {
        Demosaic demosaic{frame.width};
        std::vector<uint8_t> out(*image_bytes(settings.pixel_format, frame.width, frame.height));
        EXPECT_TRUE(demosaic.convert(frame, settings, out));
        return out;
    }

    // Settings.h's tolerance for gbtf on Vulkan, and for the filters after it, on camera images: at least 90% of the
    // bytes equal, a mean difference of 0.25 or less, at most 0.25% of the pixels with a byte more than 4 apart and none
    // more than 64. A pixel is 3 bytes of RGB8 or BGR8, 2 of 4:2:2, 1 of NV12. The fractions need pixels: a smaller
    // image is only held to the largest difference, as a pixel or two decide them. Other interpolations give the same
    // bytes.
    testing::AssertionResult matches(std::span<uint8_t const> gpu, std::span<uint8_t const> cpu, Settings const& settings)
    {
        if (settings.detail.interpolation != Interpolation::gbtf)
        {
            if (std::ranges::equal(gpu, cpu))
            {
                return testing::AssertionSuccess();
            }
            return testing::AssertionFailure() << "codes differ";
        }
        std::size_t group = 1;
        if (settings.pixel_format == pfnc::RGB8 or settings.pixel_format == pfnc::BGR8)
        {
            group = 3;
        }
        else if (std::ranges::contains(std::span{YCBCR}.first(3), settings.pixel_format))
        {
            group = 2;
        }
        if (gpu.size() != cpu.size() or gpu.size() % group != 0)
        {
            return testing::AssertionFailure() << "sizes differ";
        }
        std::size_t equal = 0;
        std::size_t total = 0;
        std::size_t far = 0;
        int largest = 0;
        for (std::size_t i = 0; i < gpu.size(); i += group)
        {
            int pixel = 0;
            for (std::size_t j = i; j < i + group; ++j)
            {
                int const difference = std::abs(gpu[j] - cpu[j]);
                equal += difference == 0;
                total += static_cast<std::size_t>(difference);
                pixel = std::max(pixel, difference);
            }
            far += pixel > 4;
            largest = std::max(largest, pixel);
        }
        std::size_t const pixels = gpu.size() / group;
        bool const counted = pixels < 4096 or (10 * equal >= 9 * gpu.size() and 4 * total <= gpu.size() and 400 * far <= pixels);
        if (counted and largest <= 64)
        {
            return testing::AssertionSuccess();
        }
        return testing::AssertionFailure() << equal << " of " << gpu.size() << " bytes equal, mean difference "
                                           << static_cast<double>(total) / static_cast<double>(gpu.size()) << ", " << far
                                           << " of " << pixels << " pixels more than 4 apart, largest " << largest;
    }

    // A camera image as the tolerance of gbtf is stated for, rows followed by padding bytes: a coloured, smoothly shaded
    // scene across a sharp diagonal edge, with slight noise. On noise such as pattern()'s, gbtf's gradients are steep
    // everywhere and fp16 keeps fewer bytes equal.
    std::vector<uint8_t> scene(uint32_t pixel_format, uint32_t width, uint32_t height, uint16_t padding)
    {
        Format const format = *format_of(pixel_format);
        double const full = full_scale(format.depth);
        std::array<double, 3> const colour{0.55, 0.4, 0.3};
        std::vector<uint8_t> payload;
        for (uint32_t y = 0; y < height; ++y)
        {
            std::vector<uint16_t> row;
            for (uint32_t x = 0; x < width; ++x)
            {
                int const channel = (static_cast<int>(x & 1) ^ format.red_x) + (static_cast<int>(y & 1) ^ format.red_y);
                double shade = 0.75 + 0.2 * std::sin(0.3 * x + 0.2 * y);
                if (2 * x + y < width)
                {
                    shade *= 0.35;
                }
                double const noise = 0.004 * static_cast<double>((7 * x + 13 * y) % 5);
                row.push_back(static_cast<uint16_t>(std::lround(full * (colour[static_cast<std::size_t>(channel)] * shade + noise))));
            }
            std::vector<uint8_t> const line = encode(row, width, format.depth);
            payload.insert(payload.end(), line.begin(), line.end());
            payload.resize(payload.size() + padding);
        }
        return payload;
    }

    // None, each number of median passes, guided over 5 x 5 then 3 x 3 windows.
    Detail filter_of(int index)
    {
        if (index > MAX_MEDIAN_PASSES + 1)
        {
            return {.false_colour = FalseColour::guided, .guided_window = GuidedWindow::three};
        }
        if (index > MAX_MEDIAN_PASSES)
        {
            return {.false_colour = FalseColour::guided};
        }
        if (index > 0)
        {
            return {.false_colour = FalseColour::median, .median_passes = static_cast<uint8_t>(index)};
        }
        return {};
    }

    std::vector<Settings> combinations()
    {
        std::vector<Settings> all;
        for (int i = 0; i < 32; ++i)
        {
            Settings settings;
            settings.black = 0.05f;
            settings.white = 0.9f;
            settings.gains = {1.8f, 1.0f, 1.5f};
            if ((i & 1) != 0)
            {
                settings.curve = Curve::srgb;
            }
            if ((i & 2) != 0)
            {
                settings.matrix = {1.6f, -0.4f, -0.2f, -0.3f, 1.5f, -0.2f, -0.1f, -0.5f, 1.6f};
            }
            settings.reverse_x = (i & 4) != 0;
            settings.reverse_y = (i & 8) != 0;
            if ((i & 16) != 0)
            {
                settings.pixel_format = pfnc::BGR8;
            }
            settings.detail = filter_of((i % 6 + i / 6) % 6);
            all.push_back(settings);
            settings.gamma = std::array{GAMMA_MIN, 1.45f, GAMMA_MAX}[i % 3];
            all.push_back(settings);
            settings.gamma = 1.0f;
            settings.black_offsets = {0.03f, 0.0f, 0.08f};
            all.push_back(settings);
        }
        return all;
    }
}

TEST(VulkanDemosaic, matches_the_cpu_exactly_for_every_format_and_setting)
{
    std::vector<VulkanDemosaic> demosaics = open_devices(WIDTH + 2, HEIGHT);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    std::vector<Settings> const settings = combinations();
    for (VulkanDemosaic& demosaic : demosaics)
    {
        for (uint32_t pixel_format : BAYER)
        {
            // Odd padding can put a packed row at an odd address.
            uint16_t const padding = 3;
            Format const format = *format_of(pixel_format);
            uint32_t const width = WIDTH / alignment(format.depth) * alignment(format.depth);
            std::vector<uint8_t> payload = pattern((line_bytes(format, width) + padding) * HEIGHT);
            Frame const frame = frame_of(payload, pixel_format, width, HEIGHT, padding);
            for (std::size_t i = 0; i < settings.size(); ++i)
            {
                std::vector<uint8_t> out(std::size_t{width} * HEIGHT * 3);
                ASSERT_TRUE(demosaic.convert(frame, settings[i], out));
                ASSERT_EQ(out, on_cpu(frame, settings[i])) << demosaic.device() << " " << std::hex << pixel_format << std::dec
                                                           << " combination " << i;
            }
        }
    }
}

TEST(VulkanDemosaic, every_interpolation_matches_the_cpu)
{
    std::vector<VulkanDemosaic> demosaics = open_devices(100, 90);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    std::vector<Settings> const settings = combinations();
    for (VulkanDemosaic& demosaic : demosaics)
    {
        for (Interpolation interpolation : {Interpolation::malvar, Interpolation::gbtf, Interpolation::mlri})
        {
            std::vector<std::vector<uint8_t>> payloads;
            std::vector<Frame> frames;
            auto add = [&](uint32_t pixel_format, uint32_t width, uint32_t height, uint16_t padding)
            {
                if (interpolation == Interpolation::gbtf)
                {
                    payloads.push_back(scene(pixel_format, width, height, padding));
                }
                else
                {
                    payloads.push_back(pattern((line_bytes(*format_of(pixel_format), width) + padding) * height));
                }
                frames.push_back(frame_of(payloads.back(), pixel_format, width, height, padding));
            };
            // Smallest first: mlri's buffer then grows.
            add(pfnc::BayerBG8, 4, 3, 0);
            // Large frames have tiles away from the edges.
            add(pfnc::BayerGR8, 100, 90, 0);
            add(pfnc::BayerRG12p, 100, 90, 0);
            add(pfnc::BayerGB12, 100, 90, 3);
            add(pfnc::BayerBG12Packed, 100, 90, 0);
            for (uint32_t pixel_format : BAYER)
            {
                Format const format = *format_of(pixel_format);
                add(pixel_format, WIDTH / alignment(format.depth) * alignment(format.depth), HEIGHT, 3);
            }
            for (Frame const& frame : frames)
            {
                for (std::size_t i = 0; i < settings.size(); ++i)
                {
                    Settings s = settings[i];
                    s.detail.interpolation = interpolation;
                    std::vector<uint8_t> out(std::size_t{frame.width} * frame.height * 3);
                    ASSERT_TRUE(demosaic.convert(frame, s, out)) << demosaic.device();
                    ASSERT_TRUE(matches(out, on_cpu(frame, s), s)) << demosaic.device() << " " << static_cast<int>(interpolation) << " "
                                                                   << std::hex << frame.pixel_format << std::dec << " " << frame.width
                                                                   << " combination " << i;
                }
            }
        }
    }
}

namespace
{
    // GBTF's walker computes the R'G'B' codes of FalseColour::quad as those of RGB8 output: both give the same bytes.
    constexpr int QUAD_TOLERANCE = 0;

    // FalseColour::quad's 4:2:2 of R'G'B' codes, an even height, with Demosaic.cc's integers.
    std::vector<uint8_t> quad_reference(std::vector<uint8_t> const& rgb, uint32_t width, uint32_t height, uint32_t pixel_format)
    {
        Transform const t = transform(Encoding::rgb, target_of(pixel_format)->encoding);
        int const quads = static_cast<int>(width / 2);
        auto mirrored = [&](int q)
        {
            int const period = 2 * (quads - 1);
            q = std::abs(q) % period;
            if (q >= quads)
            {
                q = period - q;
            }
            return static_cast<std::size_t>(q);
        };
        auto code = [&](std::size_t y, std::size_t x, std::size_t k)
        {
            return int{rgb[(y * width + x) * 3 + k]};
        };
        std::vector<uint8_t> out(std::size_t{width} * height * 2);
        for (std::size_t y = 0; y < height; ++y)
        {
            for (std::size_t x = 0; x < width; ++x)
            {
                int const sum = t.matrix[0] * code(y, x, 0) + t.matrix[1] * code(y, x, 1) + t.matrix[2] * code(y, x, 2) + t.offset[0];
                out[(y * width + x) * 2] = static_cast<uint8_t>(std::clamp(sum >> 16, 0, 255));
            }
        }
        for (std::size_t top = 0; top < height; top += 2)
        {
            std::vector<std::array<int, 2>> raw(static_cast<std::size_t>(quads));
            for (std::size_t q = 0; q < raw.size(); ++q)
            {
                for (std::size_t c = 0; c < 2; ++c)
                {
                    for (std::size_t k = 0; k < 3; ++k)
                    {
                        int const sum = code(top, 2 * q, k) + code(top, 2 * q + 1, k) + code(top + 1, 2 * q, k) + code(top + 1, 2 * q + 1, k);
                        raw[q][c] += t.matrix[3 * (c + 1) + k] * sum;
                    }
                }
            }
            auto median = [&](int q, std::size_t c)
            {
                std::array<int, 3> v{raw[mirrored(q - 1)][c], raw[mirrored(q)][c], raw[mirrored(q + 1)][c]};
                std::ranges::sort(v);
                return v[1];
            };
            for (int q = 0; q < quads; ++q)
            {
                for (std::size_t c = 0; c < 2; ++c)
                {
                    int const filtered = median(q - 1, c) + 2 * median(q, c) + median(q + 1, c);
                    uint8_t const value = static_cast<uint8_t>(std::clamp((filtered + t.offset[c + 1] * 16) >> 20, 0, 255));
                    for (std::size_t y : {top, top + 1})
                    {
                        out[(y * width + 2 * static_cast<std::size_t>(q)) * 2 + 1 + 2 * c] = value;
                    }
                }
            }
        }
        return out;
    }

    // Saturated colours that change at every quad column, and every 6 rows: chroma edges on every quad, the walker's
    // strip boundaries and the first and last quads among them.
    std::vector<uint8_t> quad_colours(uint32_t pixel_format, uint32_t width, uint32_t height)
    {
        Format const format = *format_of(pixel_format);
        uint16_t const full = static_cast<uint16_t>(full_scale(format.depth));
        constexpr std::array<std::array<double, 3>, 6> PALETTE{{
            {0.9, 0.1, 0.1}, {0.1, 0.8, 0.2}, {0.1, 0.2, 0.9}, {0.9, 0.8, 0.1}, {0.8, 0.1, 0.8}, {0.5, 0.5, 0.5}}};
        std::vector<uint16_t> samples;
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                std::size_t const colour = (x / 2 * 7 + x / 2 * x / 2 * 3 + y / 6 * 5) % PALETTE.size();
                std::size_t const channel = static_cast<std::size_t>((static_cast<int>(x & 1) ^ format.red_x)
                                                                     + (static_cast<int>(y & 1) ^ format.red_y));
                samples.push_back(static_cast<uint16_t>(std::lround(full * PALETTE[colour][channel])));
            }
        }
        return encode(samples, width, format.depth);
    }
}

TEST(VulkanDemosaic, quad_filters_the_chroma_of_the_walkers_codes)
{
    std::vector<VulkanDemosaic> demosaics = open_devices(200, 90);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    constexpr std::array<uint32_t, 3> OUTPUTS{pfnc::YCbCr601_422_8, pfnc::YCbCr422_8, pfnc::YCbCr709_422_8};
    for (VulkanDemosaic& demosaic : demosaics)
    {
        std::vector<std::vector<uint8_t>> payloads;
        std::vector<Frame> frames;
        auto add = [&](std::vector<uint8_t> payload, uint32_t pixel_format, uint32_t width, uint32_t height, uint16_t padding)
        {
            payloads.push_back(std::move(payload));
            frames.push_back(frame_of(payloads.back(), pixel_format, width, height, padding));
        };
        add(scene(pfnc::BayerBG8, 4, 4, 0), pfnc::BayerBG8, 4, 4, 0);
        add(scene(pfnc::BayerGB12, 38, 20, 3), pfnc::BayerGB12, 38, 20, 3);
        add(scene(pfnc::BayerGR8, 100, 90, 0), pfnc::BayerGR8, 100, 90, 0);
        // Past several of the walker's strips of 40 columns, unflipped then flipped.
        add(quad_colours(pfnc::BayerGR12, 200, 64), pfnc::BayerGR12, 200, 64, 0);
        add(quad_colours(pfnc::BayerRG8, 200, 64), pfnc::BayerRG8, 200, 64, 0);
        add(quad_colours(pfnc::BayerGB8, 6, 4), pfnc::BayerGB8, 6, 4, 0);
        for (Frame const& frame : frames)
        {
            for (int i = 0; i < 12; ++i)
            {
                Settings settings;
                settings.black = 0.05f;
                settings.white = 0.9f;
                settings.gains = {1.8f, 1.0f, 1.5f};
                settings.curve = Curve::srgb;
                if ((i & 1) != 0)
                {
                    settings.matrix = {1.6f, -0.4f, -0.2f, -0.3f, 1.5f, -0.2f, -0.1f, -0.5f, 1.6f};
                }
                settings.reverse_x = (i & 2) != 0;
                settings.reverse_y = (i & 4) != 0;
                settings.detail.interpolation = Interpolation::gbtf;
                std::vector<uint8_t> codes(std::size_t{frame.width} * frame.height * 3);
                ASSERT_TRUE(demosaic.convert(frame, settings, codes)) << demosaic.device();
                settings.pixel_format = OUTPUTS[static_cast<std::size_t>(i) % OUTPUTS.size()];
                settings.detail.false_colour = FalseColour::quad;
                std::vector<uint8_t> out(std::size_t{frame.width} * frame.height * 2);
                ASSERT_TRUE(demosaic.convert(frame, settings, out)) << demosaic.device();
                std::vector<uint8_t> const expected = quad_reference(codes, frame.width, frame.height, settings.pixel_format);
                std::string const where = std::format("{} {:#x} {}x{} setting {}", demosaic.device(), frame.pixel_format, frame.width,
                                                      frame.height, i);
                for (std::size_t b = 0; b < out.size(); ++b)
                {
                    ASSERT_LE(std::abs(out[b] - expected[b]), QUAD_TOLERANCE) << where << " byte " << b << " pixel " << b / 2 % frame.width
                                                                              << " row " << b / 2 / frame.width;
                }
                EXPECT_TRUE(matches(out, on_cpu(frame, settings), settings)) << where;
            }
        }
    }
}

TEST(VulkanDemosaic, quad_needs_gbtf_4_2_2_output_and_an_even_height)
{
    std::vector<VulkanDemosaic> demosaics = open_devices(8, 5);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    std::vector<uint8_t> payload = pattern(8 * 5);
    std::vector<uint8_t> out(8 * 5 * 3);
    Settings settings;
    settings.detail = {.interpolation = Interpolation::gbtf, .false_colour = FalseColour::quad};
    for (VulkanDemosaic& demosaic : demosaics)
    {
        settings.pixel_format = pfnc::RGB8;
        EXPECT_EQ(error_of(demosaic.convert(frame_of(payload, pfnc::BayerRG8, 8, 4), settings, out)), Errc::not_implemented)
            << demosaic.device();
        settings.pixel_format = pfnc::YCbCr601_422_8;
        EXPECT_EQ(error_of(demosaic.convert(frame_of(payload, pfnc::BayerRG8, 8, 5), settings, out)), Errc::not_implemented)
            << demosaic.device();
        EXPECT_TRUE(demosaic.convert(frame_of(payload, pfnc::BayerRG8, 8, 4), settings, out)) << demosaic.device();
        for (Interpolation interpolation : {Interpolation::bilinear, Interpolation::malvar, Interpolation::mlri,
                                            Interpolation::directional, Interpolation::malvar_quad})
        {
            settings.detail.interpolation = interpolation;
            EXPECT_EQ(error_of(demosaic.convert(frame_of(payload, pfnc::BayerRG8, 8, 4), settings, out)), Errc::not_implemented)
                << demosaic.device() << " " << static_cast<int>(interpolation);
        }
        settings.detail.interpolation = Interpolation::gbtf;
    }
}

TEST(VulkanDemosaic, false_colour_filters_mirror_small_images_as_the_cpu)
{
    std::vector<VulkanDemosaic> demosaics = open_devices(WIDTH, HEIGHT);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    for (VulkanDemosaic& demosaic : demosaics)
    {
        for (auto [width, height, steep] : {std::tuple{4u, 3u, false}, std::tuple{6u, 5u, false}, std::tuple{34u, 17u, false},
                                            std::tuple{34u, 17u, true}})
        {
            std::vector<uint8_t> payload = pattern(std::size_t{width} * height * 2);
            std::vector<uint8_t> camera = scene(pfnc::BayerGR12, width, height, 0);
            if (steep)
            {
                // Red and blue change 37 times as much as green: the guided filter's slopes reach their limit.
                for (uint32_t y = 0; y < height; ++y)
                {
                    for (uint32_t x = 0; x < width; ++x)
                    {
                        uint32_t const step = (x / 2 + y / 2) % 3;
                        uint16_t sample = static_cast<uint16_t>(1000 + 40 * step);
                        if ((x + y) % 2 != 0)
                        {
                            sample = static_cast<uint16_t>(200 + 1500 * step);
                        }
                        std::memcpy(payload.data() + 2 * (y * width + x), &sample, sizeof(sample));
                    }
                }
            }
            for (int filter = 1; filter <= MAX_MEDIAN_PASSES + 2; ++filter)
            {
                for (Interpolation interpolation : {Interpolation::malvar, Interpolation::gbtf, Interpolation::mlri})
                {
                    Frame frame = frame_of(payload, pfnc::BayerGR12, width, height);
                    if (interpolation == Interpolation::gbtf and not steep)
                    {
                        frame = frame_of(camera, pfnc::BayerGR12, width, height);
                    }
                    Settings settings;
                    settings.detail = filter_of(filter);
                    settings.detail.interpolation = interpolation;
                    std::vector<uint8_t> out(std::size_t{width} * height * 3);
                    if (auto converted = demosaic.convert(frame, settings, out); not converted)
                    {
                        ASSERT_EQ(converted.error(), Errc::not_implemented) << demosaic.device();
                        ASSERT_EQ(interpolation, Interpolation::mlri) << demosaic.device();
                        continue;
                    }
                    ASSERT_TRUE(matches(out, on_cpu(frame, settings), settings)) << demosaic.device() << " " << width << "x" << height
                                                                                 << " filter " << filter << " "
                                                                                 << static_cast<int>(interpolation);
                }
            }
        }
    }
}

TEST(VulkanDemosaic, matches_the_cpu_for_every_input_and_output)
{
    constexpr uint32_t height = HEIGHT - 1;
    std::vector<VulkanDemosaic> demosaics = open_devices(WIDTH + 2, height);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    std::vector<uint32_t> inputs{pfnc::RGB8, pfnc::BGR8, pfnc::YUV422_8, pfnc::YUV422_8_UYVY, pfnc::YCbCr422_8, pfnc::YCbCr601_422_8,
                                 pfnc::YCbCr601_422_8_CbYCrY};
    inputs.insert(inputs.end(), BAYER.begin(), BAYER.end());
    std::vector<Settings> const settings = combinations();
    for (VulkanDemosaic& demosaic : demosaics)
    {
        for (uint32_t pixel_format : inputs)
        {
            uint16_t const padding = 3;
            Format const format = *format_of(pixel_format);
            uint32_t const width = WIDTH / alignment(format.depth) * alignment(format.depth);
            std::vector<uint8_t> payload = pattern((line_bytes(format, width) + padding) * height);
            Frame const frame = frame_of(payload, pixel_format, width, height, padding);
            std::vector<uint8_t> camera;
            std::size_t step = 1;
            std::vector<Interpolation> interpolations{Interpolation::malvar};
            if (format.layout == Layout::bayer)
            {
                camera = scene(pixel_format, width, height, padding);
                step = 5;
                interpolations.push_back(Interpolation::gbtf);
            }
            for (std::size_t i = 0; i < settings.size(); i += step)
            {
                std::vector<uint32_t> outputs{settings[i].pixel_format};
                outputs.insert(outputs.end(), YCBCR.begin(), YCBCR.end());
                for (Interpolation interpolation : interpolations)
                {
                    for (uint32_t output : outputs)
                    {
                        Settings converted = settings[i];
                        converted.pixel_format = output;
                        converted.detail.interpolation = interpolation;
                        Frame input = frame;
                        if (interpolation == Interpolation::gbtf)
                        {
                            input = frame_of(camera, pixel_format, width, height, padding);
                        }
                        std::vector<uint8_t> out(*image_bytes(output, width, height));
                        ASSERT_TRUE(demosaic.convert(input, converted, out));
                        ASSERT_TRUE(matches(out, on_cpu(input, converted), converted))
                            << demosaic.device() << " " << std::hex << pixel_format << " to " << output << std::dec << " "
                            << static_cast<int>(interpolation) << " combination " << i;
                    }
                }
            }
        }
    }
}

TEST(VulkanDemosaic, gbtf_mlri_draw_thin_lines_without_dark_or_green_dots)
{
    std::vector<VulkanDemosaic> demosaics = open_devices(THIN_LINES_WIDTH, THIN_LINES_HEIGHT);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    std::vector<uint8_t> payload = thin_lines();
    Frame const frame = frame_of(payload, pfnc::BayerRG8, THIN_LINES_WIDTH, THIN_LINES_HEIGHT);
    for (VulkanDemosaic& demosaic : demosaics)
    {
        for (Interpolation interpolation : {Interpolation::gbtf, Interpolation::mlri})
        {
            Settings settings;
            settings.detail.interpolation = interpolation;
            std::vector<uint8_t> out(std::size_t{THIN_LINES_WIDTH} * THIN_LINES_HEIGHT * 3);
            ASSERT_TRUE(demosaic.convert(frame, settings, out)) << demosaic.device();
            EXPECT_LT(darkest_on_thin_lines(out), 32.0) << demosaic.device() << " " << static_cast<int>(interpolation);
            EXPECT_LT(greenest_on_thin_lines(out), 80) << demosaic.device() << " " << static_cast<int>(interpolation);
            EXPECT_TRUE(matches(out, on_cpu(frame, settings), settings)) << demosaic.device() << " " << static_cast<int>(interpolation);
        }
    }
}

TEST(VulkanDemosaic, bilinear_gives_the_cpu_malvar_codes)
{
    std::vector<VulkanDemosaic> demosaics = open_devices(WIDTH, HEIGHT);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    std::vector<uint8_t> payload = pattern(WIDTH * HEIGHT * 2);
    Frame const frame = frame_of(payload, pfnc::BayerGB12, WIDTH, HEIGHT);
    for (VulkanDemosaic& demosaic : demosaics)
    {
        for (Settings const& malvar : combinations())
        {
            Settings bilinear = malvar;
            bilinear.detail.interpolation = Interpolation::bilinear;
            std::vector<uint8_t> out(std::size_t{WIDTH} * HEIGHT * 3);
            ASSERT_TRUE(demosaic.convert(frame, bilinear, out));
            ASSERT_EQ(out, on_cpu(frame, malvar)) << demosaic.device() << " filter " << static_cast<int>(malvar.detail.false_colour);
        }
    }
}

TEST(VulkanDemosaic, extreme_settings_give_the_expected_codes)
{
    std::vector<VulkanDemosaic> demosaics = open_devices(8, 6);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    // A coefficient just under 8 keeps its sign: 16 of 255 times 8 is code 128.
    Format const format8 = *format_of(pfnc::BayerRG8);
    std::vector<uint8_t> grey = encode(mosaic(format8, 8, 6, {16, 16, 16}), 8, format8.depth);
    Settings mixing;
    mixing.matrix[0] = std::nextafter(MAX_COEFFICIENT, 0.0f);

    std::vector<uint8_t> out(8 * 6 * 3);
    auto flat = [](std::array<uint8_t, 3> pixel)
    {
        std::vector<uint8_t> image;
        for (int i = 0; i < 8 * 6; ++i)
        {
            image.insert(image.end(), pixel.begin(), pixel.end());
        }
        return image;
    };
    for (VulkanDemosaic& demosaic : demosaics)
    {
        ASSERT_TRUE(demosaic.convert(frame_of(grey, pfnc::BayerRG8, 8, 6), mixing, out));
        EXPECT_EQ(out, flat({128, 16, 16})) << demosaic.device();
    }
}

TEST(VulkanDemosaic, pinned_buffers_are_used_in_place)
{
    std::vector<VulkanDemosaic> demosaics = open_devices(WIDTH, HEIGHT);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    Settings settings;
    settings.curve = Curve::srgb;
    settings.matrix = {1.6f, -0.4f, -0.2f, -0.3f, 1.5f, -0.2f, -0.1f, -0.5f, 1.6f};
    std::size_t const image = std::size_t{WIDTH} * HEIGHT * 3;
    for (VulkanDemosaic& demosaic : demosaics)
    {
        std::vector<uint8_t> payload = pattern(1 + WIDTH * HEIGHT * 2);
        std::vector<uint8_t> outputs(2 * image + 4);
        auto pinned = demosaic.pin(payload);
        if (not pinned)
        {
            EXPECT_EQ(pinned.error(), Errc::not_implemented) << demosaic.device();
            continue;
        }
        ASSERT_TRUE(demosaic.pin(outputs));
        std::vector<uint8_t> source(payload.begin() + 1, payload.end());
        Frame frame = frame_of(source, pfnc::BayerGR12, WIDTH, HEIGHT);
        std::vector<uint8_t> const expected = on_cpu(frame, settings);
        frame.buffer = std::span{payload}.subspan(1);

        std::span<uint8_t> const aligned = std::span{outputs}.first(image);
        ASSERT_TRUE(demosaic.submit(frame, settings, aligned));
        auto completion = demosaic.wait(nanoseconds::max());
        ASSERT_TRUE(completion);
        EXPECT_TRUE(completion->source_pinned) << demosaic.device();
        EXPECT_TRUE(completion->target_pinned) << demosaic.device();
        EXPECT_EQ(completion->upload, 0ns);
        EXPECT_EQ(completion->readback, 0ns);
        EXPECT_TRUE(std::equal(aligned.begin(), aligned.end(), expected.begin(), expected.end())) << demosaic.device();

        std::span<uint8_t> const unaligned = std::span{outputs}.subspan(image + 1, image);
        ASSERT_TRUE(demosaic.submit(frame, settings, unaligned));
        completion = demosaic.wait(nanoseconds::max());
        ASSERT_TRUE(completion);
        EXPECT_TRUE(completion->source_pinned);
        EXPECT_FALSE(completion->target_pinned);
        EXPECT_TRUE(std::equal(unaligned.begin(), unaligned.end(), expected.begin(), expected.end())) << demosaic.device();
        EXPECT_EQ(outputs[image], 0) << "written outside the output";

        std::vector<uint8_t> pages(3 * 4096);
        std::span<uint8_t> const page = std::span{pages}.subspan(4096 - reinterpret_cast<uintptr_t>(pages.data()) % 4096, 4096);
        ASSERT_TRUE(demosaic.pin(page.first(16)));
        std::span<uint8_t> const beside = page.subspan(1024, image);
        ASSERT_TRUE(demosaic.submit(frame, settings, beside));
        completion = demosaic.wait(nanoseconds::max());
        ASSERT_TRUE(completion);
        EXPECT_FALSE(completion->target_pinned) << demosaic.device();
        EXPECT_TRUE(std::equal(beside.begin(), beside.end(), expected.begin(), expected.end())) << demosaic.device();
        demosaic.unpin(page.first(16));

        demosaic.unpin(payload);
        demosaic.unpin(outputs);
        std::vector<uint8_t> staged(image);
        ASSERT_TRUE(demosaic.submit(frame, settings, staged));
        completion = demosaic.wait(nanoseconds::max());
        ASSERT_TRUE(completion);
        EXPECT_FALSE(completion->source_pinned);
        EXPECT_FALSE(completion->target_pinned);
        EXPECT_EQ(staged, expected) << demosaic.device();
    }
}

TEST(VulkanDemosaic, pinned_ycbcr_422_is_written_in_place_at_any_even_address)
{
    std::vector<VulkanDemosaic> demosaics = open_devices(WIDTH, HEIGHT);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    Settings settings;
    settings.pixel_format = pfnc::YCbCr601_422_8;
    std::vector<uint8_t> payload = pattern(WIDTH * HEIGHT * 2);
    Frame const frame = frame_of(payload, pfnc::BayerGR12, WIDTH, HEIGHT);
    std::vector<uint8_t> const expected = on_cpu(frame, settings);
    for (VulkanDemosaic& demosaic : demosaics)
    {
        std::vector<uint8_t> outputs(expected.size() + 8);
        if (auto pinned = demosaic.pin(outputs); not pinned)
        {
            EXPECT_EQ(pinned.error(), Errc::not_implemented) << demosaic.device();
            continue;
        }
        // Pairs of pixels on 32-bit words, then halfway.
        for (std::size_t offset : {std::size_t{4}, std::size_t{6}})
        {
            std::span<uint8_t> const out = std::span{outputs}.subspan(offset, expected.size());
            ASSERT_TRUE(demosaic.submit(frame, settings, out));
            auto const completion = demosaic.wait(nanoseconds::max());
            ASSERT_TRUE(completion);
            EXPECT_TRUE(completion->target_pinned) << demosaic.device();
            EXPECT_TRUE(std::equal(out.begin(), out.end(), expected.begin(), expected.end())) << demosaic.device() << " at " << offset;
        }
        demosaic.unpin(outputs);
    }
}

TEST(VulkanDemosaic, writes_a_pinned_dma_buf_at_its_offset_and_pitch)
{
    std::vector<VulkanDemosaic> demosaics = open_devices(WIDTH, HEIGHT);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    // Twice as wide as the image, one row more: room for RGB8 rows and an offset of one row.
    Surface surface{2 * WIDTH, HEIGHT + 1};
    if (not surface.valid())
    {
        GTEST_SKIP() << "no dma-buf: no NvBufSurface or /dev/udmabuf, or the allocation failed";
    }
    DmaBufImage const plane = surface.image();
    std::vector<uint8_t> payload = pattern(WIDTH * HEIGHT * 3 / 2);
    Frame const frame = frame_of(payload, pfnc::BayerRG12p, WIDTH, HEIGHT);
    Settings settings;
    settings.curve = Curve::srgb;
    settings.matrix = {1.6f, -0.4f, -0.2f, -0.3f, 1.5f, -0.2f, -0.1f, -0.5f, 1.6f};
    settings.reverse_y = true;
    std::size_t checked = 0;
    for (VulkanDemosaic& demosaic : demosaics)
    {
        if (auto pinned = demosaic.pin(plane.fd); not pinned)
        {
            EXPECT_EQ(pinned.error(), Errc::not_implemented) << demosaic.device();
            continue;
        }
        for (uint32_t output : {pfnc::YCbCr601_422_8, pfnc::RGB8})
        {
            Settings converted = settings;
            converted.pixel_format = output;
            std::vector<uint8_t> const expected = on_cpu(frame, converted);
            std::size_t const row = expected.size() / HEIGHT;
            for (std::size_t offset : {plane.offset, plane.offset + plane.pitch})
            {
                std::span<uint8_t> mapped = surface.map();
                ASSERT_FALSE(mapped.empty());
                std::ranges::fill(mapped, 0xa5);
                surface.unmap();
                ASSERT_TRUE(demosaic.submit(frame, converted, DmaBufImage{plane.fd, offset, plane.pitch}));
                auto const completion = demosaic.wait(nanoseconds::max());
                ASSERT_TRUE(completion);
                EXPECT_TRUE(completion->target_pinned);
                EXPECT_EQ(completion->readback, 0ns);

                mapped = surface.map();
                ASSERT_FALSE(mapped.empty());
                for (std::size_t y = 0; y < HEIGHT; ++y)
                {
                    std::span<uint8_t const> const written = mapped.subspan(offset + y * plane.pitch, row);
                    ASSERT_TRUE(std::ranges::equal(written, std::span{expected}.subspan(y * row, row)))
                        << demosaic.device() << " " << std::hex << output << std::dec << " row " << y << " at " << offset;
                    EXPECT_EQ(mapped[offset + y * plane.pitch + row], 0xa5) << "written past row " << y;
                }
                if (offset > 0)
                {
                    EXPECT_EQ(mapped[offset - 1], 0xa5) << "written before the image";
                }
                surface.unmap();
                ++checked;
            }
        }

        Settings const ycbcr{.pixel_format = pfnc::YCbCr601_422_8};
        DmaBufImage image = plane;
        image.pitch = 2 * WIDTH - 4;
        EXPECT_EQ(error_of(demosaic.submit(frame, ycbcr, image)), Errc::out_of_range) << "pitch under a row";
        image.pitch = plane.pitch + 2;
        EXPECT_EQ(error_of(demosaic.submit(frame, ycbcr, image)), Errc::out_of_range) << "unaligned pitch";
        image = plane;
        image.offset = plane.offset + 2;
        EXPECT_EQ(error_of(demosaic.submit(frame, ycbcr, image)), Errc::out_of_range) << "unaligned offset";
        off_t const size = ::lseek(plane.fd, 0, SEEK_END);
        image.offset = static_cast<std::size_t>(size) - (HEIGHT - 1) * plane.pitch - 2 * WIDTH + 4;
        EXPECT_EQ(error_of(demosaic.submit(frame, ycbcr, image)), Errc::out_of_range) << "past the end";
        EXPECT_EQ(error_of(demosaic.submit(frame_of(payload, pfnc::BayerRG12p, WIDTH, HEIGHT - 1),
                                           {.pixel_format = pfnc::YCbCr601_420_8_YY_CbCr_Semiplanar}, plane)),
                  Errc::not_implemented);
        demosaic.unpin(plane.fd);
    }
    if (checked == 0)
    {
        GTEST_SKIP() << "no device imports a dma-buf";
    }
}

TEST(VulkanDemosaic, zero_timeout_polls)
{
    std::vector<VulkanDemosaic> demosaics = open_devices(WIDTH, HEIGHT);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    std::vector<uint8_t> payload = pattern(WIDTH * HEIGHT);
    Frame const frame = frame_of(payload, pfnc::BayerBG8, WIDTH, HEIGHT);
    for (VulkanDemosaic& demosaic : demosaics)
    {
        std::vector<uint8_t> out(std::size_t{WIDTH} * HEIGHT * 3);
        ASSERT_TRUE(demosaic.submit(frame, {}, out));
        auto const deadline = steady_clock::now() + 10s;
        auto completion = demosaic.wait(0ns);
        while (not completion)
        {
            ASSERT_EQ(completion.error(), Errc::timeout);
            ASSERT_LT(steady_clock::now(), deadline) << demosaic.device();
            completion = demosaic.wait(0ns);
        }
        EXPECT_EQ(out, on_cpu(frame, {})) << demosaic.device();
    }
}

TEST(VulkanDemosaic, probes_time_stages_without_changing_the_image)
{
    std::vector<VulkanDemosaic> demosaics = open_devices(100, 90);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    std::vector<uint8_t> payload = pattern(100 * 90);
    Frame const frame = frame_of(payload, pfnc::BayerBG8, 100, 90);
    for (VulkanDemosaic& demosaic : demosaics)
    {
        EXPECT_TRUE(demosaic.probes().empty());
        if (auto enabled = demosaic.enable_probes(); not enabled)
        {
            EXPECT_EQ(enabled.error(), Errc::not_implemented) << demosaic.device();
            continue;
        }
        for (Interpolation interpolation : {Interpolation::malvar, Interpolation::gbtf, Interpolation::mlri})
        {
            Settings settings;
            settings.detail = filter_of(MAX_MEDIAN_PASSES + 1);
            settings.detail.interpolation = interpolation;
            std::vector<uint8_t> out(std::size_t{100} * 90 * 3);
            ASSERT_TRUE(demosaic.submit(frame, settings, out)) << demosaic.device();
            auto const completion = demosaic.wait(nanoseconds::max());
            ASSERT_TRUE(completion) << demosaic.device();
            EXPECT_TRUE(matches(out, on_cpu(frame, settings), settings)) << demosaic.device() << " " << static_cast<int>(interpolation);
            if (interpolation == Interpolation::mlri)
            {
                EXPECT_LE(completion->greens, completion->dispatch);
            }
            EXPECT_LE(completion->greens + completion->filter, completion->dispatch);
            uint32_t tile_height = 32;
            if (interpolation == Interpolation::malvar)
            {
                tile_height = 16;
            }
            std::span<uint32_t const> const probes = demosaic.probes();
            ASSERT_EQ(probes.size(), std::size_t{4} * ((90 + tile_height - 1) / tile_height) * STAGES) << demosaic.device();
            // The walkers, gbtf's and the guided filter's, have no probes.
            if (interpolation != Interpolation::gbtf)
            {
                EXPECT_GT(probes[static_cast<std::size_t>(Stage::load)], 0u) << demosaic.device();
            }
        }
    }
}

TEST(VulkanDemosaic, copy_only_writes_samples_as_grey)
{
    std::vector<VulkanDemosaic> demosaics = open_devices(100, 90);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    std::vector<uint8_t> payload = pattern(100 * 90);
    Frame const frame = frame_of(payload, pfnc::BayerBG8, 100, 90);
    for (VulkanDemosaic& demosaic : demosaics)
    {
        Settings settings;
        settings.detail = {.interpolation = Interpolation::gbtf, .false_colour = FalseColour::guided};
        std::vector<uint8_t> out(std::size_t{100} * 90 * 3);
        demosaic.copy_only(true);
        ASSERT_TRUE(demosaic.convert(frame, settings, out)) << demosaic.device();
        for (std::size_t i = 0; i < payload.size(); ++i)
        {
            ASSERT_EQ(out[3 * i], payload[i]) << demosaic.device() << " " << i;
            ASSERT_EQ(out[3 * i + 1], payload[i]) << demosaic.device() << " " << i;
            ASSERT_EQ(out[3 * i + 2], payload[i]) << demosaic.device() << " " << i;
        }
        demosaic.copy_only(false);
        ASSERT_TRUE(demosaic.convert(frame, settings, out)) << demosaic.device();
        EXPECT_TRUE(matches(out, on_cpu(frame, settings), settings)) << demosaic.device();
    }
}

TEST(VulkanDemosaic, statistics_name_every_pipeline)
{
    std::vector<VulkanDemosaic> demosaics = open_devices(4, 3);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    for (VulkanDemosaic& demosaic : demosaics)
    {
        auto const statistics = demosaic.statistics();
        if (not statistics)
        {
            EXPECT_EQ(statistics.error(), Errc::not_implemented) << demosaic.device();
            continue;
        }
        auto const named = [&](std::string_view name)
        {
            return std::ranges::any_of(*statistics, [&](PipelineStatistics const& entry)
            {
                return entry.pipeline == name and not entry.values.empty();
            });
        };
        EXPECT_TRUE(named("malvar none")) << demosaic.device();
        EXPECT_TRUE(named("gbtf differences")) << demosaic.device();
        EXPECT_TRUE(named("filter guided")) << demosaic.device();
        EXPECT_TRUE(named("filter guided 3x3")) << demosaic.device();
        EXPECT_TRUE(named("gbtf quad")) << demosaic.device();
        EXPECT_TRUE(named("copy only")) << demosaic.device();
    }
}

TEST(VulkanDemosaic, gpu_devices_skip_lavapipe)
{
    open_devices(4, 3);
    auto names = VulkanDemosaic::devices();
    if (not names)
    {
        GTEST_SKIP() << "no Vulkan loader";
    }
    bool found = false;
    for (std::size_t i = 0; i < names->size(); ++i)
    {
        if ((*names)[i].starts_with("llvmpipe"))
        {
            found = true;
            EXPECT_TRUE(VulkanDemosaic::create(4, 3, i));
            EXPECT_EQ(error_of(VulkanDemosaic::create(4, 3, i, Devices::gpu)), Errc::not_available);
        }
    }
    if (not found)
    {
        GTEST_SKIP() << "no lavapipe device";
    }
}

TEST(VulkanDemosaic, refuses_what_it_cannot_convert)
{
    open_devices(4, 3);
    auto names = VulkanDemosaic::devices();
    if (not names or names->empty())
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    EXPECT_EQ(error_of(VulkanDemosaic::create(8, 8, names->size())), Errc::out_of_range);
    // More than 65535 workgroups along y, the limit of RADV and lavapipe.
    EXPECT_EQ(error_of(VulkanDemosaic::create(4, 16 * 65535 + 1)), Errc::out_of_range);

    auto demosaic = VulkanDemosaic::create(8, 8);
    ASSERT_TRUE(demosaic);
    std::vector<uint8_t> out(8 * 8 * 3);
    std::vector<uint8_t> payload(10 * 10 * 2);
    auto attempt = [&](uint32_t pixel_format, uint32_t width, uint32_t height, uint16_t padding = 0)
    {
        return error_of(demosaic->convert(frame_of(payload, pixel_format, width, height, padding), {}, out));
    };
    EXPECT_EQ(attempt(pfnc::BayerRG8, 8, 8), std::error_code{});
    EXPECT_EQ(attempt(pfnc::Mono8, 8, 8), Errc::not_implemented);
    EXPECT_EQ(attempt(pfnc::JPEG, 8, 8), Errc::not_implemented);
    Settings halved;
    halved.scale = Scale::half;
    EXPECT_EQ(error_of(demosaic->convert(frame_of(payload, pfnc::BayerRG8, 8, 8), halved, out)), Errc::not_implemented);
    Settings filtered;
    filtered.detail = {.false_colour = FalseColour::median, .median_passes = MAX_MEDIAN_PASSES + 1};
    EXPECT_EQ(error_of(demosaic->convert(frame_of(payload, pfnc::BayerRG8, 8, 8), filtered, out)), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::RGB8, 2, 1), std::error_code{});
    EXPECT_EQ(attempt(pfnc::YCbCr422_8, 2, 1), std::error_code{});
    EXPECT_EQ(attempt(pfnc::RGB8, 3, 4), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::YCbCr422_8, 10, 4), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::BayerRG8, 7, 8), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::BayerRG8, 2, 8), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::BayerRG8, 8, 2), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::BayerRG8, 10, 8), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::BayerRG8, 8, 10), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::BayerRG16, 8, 11), Errc::out_of_range);
    EXPECT_EQ(attempt(pfnc::BayerRG16, 8, 8, 10), Errc::out_of_range);
    EXPECT_EQ(error_of(demosaic->convert(frame_of(payload, pfnc::BayerRG8, 8, 8), {}, std::span{out}.first(8 * 8 * 3 - 1))),
              Errc::out_of_range);
    Settings ycbcr;
    ycbcr.pixel_format = pfnc::YCbCr709_420_8_YY_CbCr_Semiplanar;
    EXPECT_EQ(error_of(demosaic->convert(frame_of(payload, pfnc::BayerRG8, 8, 8), ycbcr, std::span{out}.first(8 * 8 * 3 / 2))),
              std::error_code{});
    EXPECT_EQ(error_of(demosaic->convert(frame_of(payload, pfnc::BayerRG8, 8, 7), ycbcr, out)), Errc::out_of_range);
    EXPECT_EQ(error_of(demosaic->convert(frame_of(payload, pfnc::BayerRG8, 8, 8), ycbcr, std::span{out}.first(8 * 8 * 3 / 2 - 1))),
              Errc::out_of_range);
}

namespace
{
    constexpr uint32_t WALKED_WIDTH = 1632;
    constexpr uint32_t WALKED_HEIGHT = 1264;
    constexpr std::array<float, 3> WALKED_GAINS{1.5f, 1.0f, 2.0f};
    // A colour checker's fit: rows summing to about 1, a few colours clipped.
    constexpr std::array<float, 9> WALKED_MATRIX{1.62f, -0.41f, -0.19f, -0.27f, 1.48f, -0.23f, -0.06f, -0.52f, 1.61f};
    constexpr std::array<float, 3> WALKED_OFFSETS{12.0f / 4095.0f, 3.0f / 4095.0f, 21.0f / 4095.0f};

    float srgb(float v)
    {
        if (v <= 0.0031308f)
        {
            return 12.92f * v;
        }
        return 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    }

    // Linear red, green and blue of a smooth image, from 0.04 to 0.96.
    std::array<float, 3> smooth(uint32_t x, uint32_t y)
    {
        std::array<float, 3> rgb{};
        for (std::size_t c = 0; c < rgb.size(); ++c)
        {
            float const phase = 2.0f * std::numbers::pi_v<float> * static_cast<float>(c) / 3.0f;
            rgb[c] = 0.5f + 0.46f * std::sin(static_cast<float>(x) / 37.0f + phase) * std::cos(static_cast<float>(y) / 29.0f - phase);
        }
        return rgb;
    }

    // calibrated: WALKED_MATRIX and WALKED_OFFSETS.
    Settings walked_settings(Interpolation interpolation, bool calibrated = false)
    {
        Settings settings;
        settings.black = 256.0f / 4095.0f;
        settings.gains = WALKED_GAINS;
        settings.curve = Curve::srgb;
        settings.pixel_format = pfnc::YCbCr601_422_8;
        settings.detail.interpolation = interpolation;
        if (calibrated)
        {
            settings.matrix = WALKED_MATRIX;
            settings.black_offsets = WALKED_OFFSETS;
        }
        return settings;
    }

    // The 12p samples of an image of linear red, green and blue under settings' black, black offsets and gains.
    template<typename Image>
    std::vector<uint8_t> payload_of(Format const& format, uint32_t width, uint32_t height, Settings const& settings, Image image)
    {
        std::vector<uint16_t> samples;
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                std::size_t const channel = static_cast<std::size_t>((static_cast<int>(x & 1) ^ format.red_x)
                                                                     + (static_cast<int>(y & 1) ^ format.red_y));
                float const black = (settings.black + settings.black_offsets[channel]) * 4095.0f;
                float const value = image(x, y)[channel] / settings.gains[channel];
                samples.push_back(static_cast<uint16_t>(std::lround(black + value * (settings.white - settings.black) * 4095.0f)));
            }
        }
        return encode(samples, width, format.depth);
    }

    std::vector<uint8_t> walked_payload(Format const& format, uint32_t width, uint32_t height, Settings const& settings)
    {
        return payload_of(format, width, height, settings, smooth);
    }

    // The largest difference to the smooth image's own Y'CbCr through the settings' matrix, of luma then chroma, inside
    // and on the 4-pixel border.
    std::array<int, 4> differences(std::span<uint8_t const> image, uint32_t width, uint32_t height, Settings const& settings)
    {
        std::array<int, 4> largest{};
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; x += 2)
            {
                std::array<float, 2> luma{};
                std::array<float, 2> chroma{};
                for (uint32_t i = 0; i < 2; ++i)
                {
                    std::array<float, 3> const linear = smooth(x + i, y);
                    std::array<float, 3> rgb{};
                    for (std::size_t c = 0; c < rgb.size(); ++c)
                    {
                        float const mixed = settings.matrix[3 * c] * linear[0] + settings.matrix[3 * c + 1] * linear[1]
                                            + settings.matrix[3 * c + 2] * linear[2];
                        rgb[c] = srgb(std::clamp(mixed, 0.0f, 1.0f));
                    }
                    float const full = 0.299f * rgb[0] + 0.587f * rgb[1] + 0.114f * rgb[2];
                    luma[i] = 16.0f + 219.0f * full;
                    chroma[0] += (128.0f + 224.0f * (rgb[2] - full) / 1.772f) / 2.0f;
                    chroma[1] += (128.0f + 224.0f * (rgb[0] - full) / 1.402f) / 2.0f;
                }
                uint8_t const* const word = image.data() + 2 * (std::size_t{y} * width + x);
                bool const border = x < 4 or x + 6 > width or y < 4 or y + 4 >= height;
                std::size_t const at = 2 * static_cast<std::size_t>(border);
                for (std::size_t i = 0; i < 2; ++i)
                {
                    largest[at] = std::max(largest[at], static_cast<int>(std::lround(std::abs(word[2 * i] - luma[i]))));
                    largest[at + 1] = std::max(largest[at + 1], static_cast<int>(std::lround(std::abs(word[2 * i + 1] - chroma[i]))));
                }
            }
        }
        return largest;
    }

    // Devices that run the interpolation: not_implemented on the others.
    std::vector<VulkanDemosaic> walkers(Interpolation interpolation)
    {
        std::vector<VulkanDemosaic> walking;
        std::vector<uint8_t> payload(8 * 4 * 3 / 2);
        std::vector<uint8_t> out(8 * 4 * 2);
        for (VulkanDemosaic& demosaic : open_devices(WALKED_WIDTH, WALKED_HEIGHT))
        {
            auto const converted = demosaic.convert(frame_of(payload, pfnc::BayerRG12p, 8, 4), walked_settings(interpolation), out);
            if (not converted)
            {
                EXPECT_EQ(converted.error(), Errc::not_implemented) << demosaic.device();
                continue;
            }
            walking.push_back(std::move(demosaic));
        }
        return walking;
    }

    struct Walk
    {
        Interpolation interpolation;
        bool calibrated; // WALKED_MATRIX and WALKED_OFFSETS
        // Of differences: the measured ones on Thor, the border's one more for the Radeon 890M (RADV), whose fp16
        // arithmetic rounds differently; calibrated, the 890M's plus one. WALKED_MATRIX clips the smooth image: Cb and
        // Cr are filtered across the kinks, and malvar_quad offsets a pixel's luma by the curve of its green, steep where
        // green clips at black.
        std::array<int, 4> bounds;
        std::array<int, 2> flat; // luma and chroma of converts_flat_patches_as_the_cpu
    };

    class Walked : public testing::TestWithParam<Walk>
    {
    };

    std::string walk_name(testing::TestParamInfo<Walk> const& info)
    {
        std::string name = "malvar_quad";
        if (info.param.interpolation == Interpolation::directional)
        {
            name = "directional";
        }
        if (info.param.calibrated)
        {
            name += "_calibrated";
        }
        return name;
    }
}

TEST_P(Walked, follows_a_smooth_image_to_its_edges)
{
    Interpolation const interpolation = GetParam().interpolation;
    std::vector<VulkanDemosaic> demosaics = walkers(interpolation);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no device runs the interpolation";
    }
    Settings const settings = walked_settings(interpolation, GetParam().calibrated);
    // Two columns of workgroups, the second partly outside; an odd number of quad rows.
    std::array<std::array<uint32_t, 2>, 4> const sizes{{{8, 4}, {40, 6}, {1000, 250}, {WALKED_WIDTH, WALKED_HEIGHT}}};
    for (VulkanDemosaic& demosaic : demosaics)
    {
        for (uint32_t pixel_format : {pfnc::BayerRG12p, pfnc::BayerBG12p})
        {
            Format const format = *format_of(pixel_format);
            for (auto [width, height] : sizes)
            {
                std::vector<uint8_t> payload = walked_payload(format, width, height, settings);
                std::vector<uint8_t> out(std::size_t{width} * height * 2);
                ASSERT_TRUE(demosaic.convert(frame_of(payload, pixel_format, width, height), settings, out)) << demosaic.device();
                std::array<int, 4> const largest = differences(out, width, height, settings);
                for (std::size_t i = 0; i < largest.size(); ++i)
                {
                    EXPECT_LE(largest[i], GetParam().bounds[i]) << demosaic.device() << " " << std::hex << pixel_format << std::dec << " " << width
                                                                << "x" << height << " measure " << i;
                }
            }
        }
    }
}

TEST_P(Walked, writes_the_same_image_wherever_it_reads_and_writes)
{
    Interpolation const interpolation = GetParam().interpolation;
    std::vector<VulkanDemosaic> demosaics = walkers(interpolation);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no device runs the interpolation";
    }
    constexpr uint32_t width = 1000;
    constexpr uint32_t height = 250;
    constexpr std::size_t image = std::size_t{width} * height * 2;
    Format const format = *format_of(pfnc::BayerBG12p);
    Settings const settings = walked_settings(interpolation, GetParam().calibrated);
    std::vector<uint8_t> payload = walked_payload(format, width, height, settings);
    Frame const frame = frame_of(payload, pfnc::BayerBG12p, width, height);
    for (VulkanDemosaic& demosaic : demosaics)
    {
        std::vector<uint8_t> expected(image);
        ASSERT_TRUE(demosaic.convert(frame, settings, expected));

        // Rows 4 bytes of padding apart, at a 4-byte aligned address in place, else staged.
        std::size_t const line = line_bytes(format, width);
        std::size_t const stride = line + 4;
        std::vector<uint8_t> padded(stride * height + 1);
        std::vector<uint8_t> out(image + 32);
        if (auto pinned = demosaic.pin(padded); not pinned)
        {
            EXPECT_EQ(pinned.error(), Errc::not_implemented) << demosaic.device();
            continue;
        }
        ASSERT_TRUE(demosaic.pin(out));
        for (std::size_t start : {std::size_t{0}, std::size_t{1}})
        {
            for (std::size_t y = 0; y < height; ++y)
            {
                std::ranges::copy(std::span{payload}.subspan(y * line, line), padded.begin() + static_cast<std::ptrdiff_t>(start + y * stride));
            }
            Frame moved = frame_of(padded, pfnc::BayerBG12p, width, height, 4);
            moved.buffer = std::span{padded}.subspan(start, stride * height);
            moved.size = moved.buffer.size();
            // 16-byte aligned in place, else staged.
            std::size_t const aligned = (16 - reinterpret_cast<uintptr_t>(out.data()) % 16) % 16;
            for (std::size_t at : {aligned, aligned + 4})
            {
                std::span<uint8_t> const target = std::span{out}.subspan(at, image);
                ASSERT_TRUE(demosaic.submit(moved, settings, target));
                auto const completion = demosaic.wait(nanoseconds::max());
                ASSERT_TRUE(completion);
                EXPECT_EQ(completion->source_pinned, start == 0) << demosaic.device();
                EXPECT_EQ(completion->target_pinned, at == aligned) << demosaic.device();
                EXPECT_TRUE(std::ranges::equal(target, expected)) << demosaic.device() << " from " << start << " to " << at;
            }
        }
        demosaic.unpin(out);
        demosaic.unpin(padded);

        Surface surface{width, height + 1};
        if (not surface.valid())
        {
            continue;
        }
        DmaBufImage const plane = surface.image();
        ASSERT_TRUE(demosaic.pin(plane.fd));
        for (std::size_t offset : {plane.offset, plane.offset + plane.pitch})
        {
            std::span<uint8_t> mapped = surface.map();
            ASSERT_FALSE(mapped.empty());
            std::ranges::fill(mapped, 0xa5);
            surface.unmap();
            ASSERT_TRUE(demosaic.submit(frame, settings, DmaBufImage{plane.fd, offset, plane.pitch}));
            ASSERT_TRUE(demosaic.wait(nanoseconds::max()));
            mapped = surface.map();
            ASSERT_FALSE(mapped.empty());
            for (std::size_t y = 0; y < height; ++y)
            {
                std::span<uint8_t const> const written = mapped.subspan(offset + y * plane.pitch, 2 * width);
                ASSERT_TRUE(std::ranges::equal(written, std::span{expected}.subspan(y * 2 * width, 2 * width)))
                    << demosaic.device() << " row " << y << " at " << offset;
                if (plane.pitch > 2 * width)
                {
                    EXPECT_EQ(mapped[offset + y * plane.pitch + 2 * width], 0xa5) << "written past row " << y;
                }
            }
            if (offset > 0)
            {
                EXPECT_EQ(mapped[offset - 1], 0xa5) << "written before the image";
            }
            surface.unmap();
        }
        DmaBufImage image_at = plane;
        image_at.offset = plane.offset + 4;
        EXPECT_EQ(error_of(demosaic.submit(frame, settings, image_at)), Errc::not_implemented);
        demosaic.unpin(plane.fd);
    }
}

// Flat patches, some clipped by the matrix: away from their edges, the CPU's Y'CbCr, whose interpolations agree there.
TEST_P(Walked, converts_flat_patches_as_the_cpu)
{
    Interpolation const interpolation = GetParam().interpolation;
    std::vector<VulkanDemosaic> demosaics = walkers(interpolation);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no device runs the interpolation";
    }
    constexpr uint32_t width = 256;
    constexpr uint32_t height = 128;
    constexpr uint32_t PATCH = 64;
    constexpr uint32_t EDGE = 8;
    constexpr std::array<std::array<float, 3>, 8> colours{{
        {0.18f, 0.18f, 0.18f}, {0.9f, 0.05f, 0.05f}, {0.05f, 0.8f, 0.1f}, {0.1f, 0.1f, 0.85f},
        {0.7f, 0.6f, 0.2f}, {0.02f, 0.01f, 0.03f}, {0.95f, 0.95f, 0.95f}, {0.4f, 0.25f, 0.6f},
    }};
    auto patches = [&](uint32_t x, uint32_t y) { return colours[(y / PATCH) * (width / PATCH) + x / PATCH]; };
    struct Case
    {
        std::array<float, 9> matrix;
        std::array<int, 2> bounds; // luma, chroma
    };
    std::vector<Case> cases{{IDENTITY, GetParam().flat}};
    if (GetParam().calibrated)
    {
        // Coefficients near MAX_COEFFICIENT, exact in fp16 and in the CPU's fixed point. Their fp16 products round to
        // 2^-8: a channel that they cancel to black is a few codes off.
        cases = {{WALKED_MATRIX, GetParam().flat}, {{7.5f, -7.25f, 0.75f, -0.5f, 2.0f, -0.5f, 0.25f, -7.75f, 7.5f}, {3, 6}}};
    }
    for (VulkanDemosaic& demosaic : demosaics)
    {
        for (uint32_t pixel_format : {pfnc::BayerRG12p, pfnc::BayerBG12p})
        {
            Format const format = *format_of(pixel_format);
            for (std::size_t i = 0; i < cases.size(); ++i)
            {
                Settings settings = walked_settings(interpolation, GetParam().calibrated);
                settings.matrix = cases[i].matrix;
                std::vector<uint8_t> payload = payload_of(format, width, height, settings, patches);
                Frame const frame = frame_of(payload, pixel_format, width, height);
                std::vector<uint8_t> out(std::size_t{width} * height * 2);
                ASSERT_TRUE(demosaic.convert(frame, settings, out)) << demosaic.device();
                Settings on_malvar = settings;
                on_malvar.detail.interpolation = Interpolation::malvar;
                std::vector<uint8_t> const expected = on_cpu(frame, on_malvar);
                std::array<int, 2> largest{};
                for (uint32_t y = 0; y < height; ++y)
                {
                    for (uint32_t x = 0; x < width; ++x)
                    {
                        if (x % PATCH < EDGE or x % PATCH >= PATCH - EDGE or y % PATCH < EDGE or y % PATCH >= PATCH - EDGE)
                        {
                            continue;
                        }
                        for (std::size_t b = 0; b < 2; ++b)
                        {
                            std::size_t const at = 2 * (std::size_t{y} * width + x) + b;
                            largest[b] = std::max(largest[b], std::abs(out[at] - expected[at]));
                        }
                    }
                }
                for (std::size_t b = 0; b < 2; ++b)
                {
                    EXPECT_LE(largest[b], cases[i].bounds[b]) << demosaic.device() << " " << std::hex << pixel_format << std::dec
                                                              << " matrix " << i << " measure " << b;
                }
            }
        }
    }
}

TEST_P(Walked, refuses_what_it_does_not_convert)
{
    Interpolation const interpolation = GetParam().interpolation;
    std::vector<VulkanDemosaic> demosaics = walkers(interpolation);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no device runs the interpolation";
    }
    std::vector<uint8_t> payload(64 * 16 * 2);
    std::vector<uint8_t> out(64 * 16 * 3);
    for (VulkanDemosaic& demosaic : demosaics)
    {
        auto attempt = [&](uint32_t pixel_format, uint32_t width, uint32_t height, Settings const& settings, uint16_t padding = 0)
        {
            return error_of(demosaic.convert(frame_of(payload, pixel_format, width, height, padding), settings, out));
        };
        Settings const walked = walked_settings(interpolation, GetParam().calibrated);
        EXPECT_EQ(attempt(pfnc::BayerRG12p, 64, 16, walked), std::error_code{});
        EXPECT_EQ(attempt(pfnc::BayerRG12p, 64, 16, walked, 4), std::error_code{});
        EXPECT_EQ(attempt(pfnc::BayerGR12p, 64, 16, walked), Errc::not_implemented);
        EXPECT_EQ(attempt(pfnc::BayerGB12p, 64, 16, walked), Errc::not_implemented);
        EXPECT_EQ(attempt(pfnc::BayerRG12, 64, 16, walked), Errc::not_implemented);
        EXPECT_EQ(attempt(pfnc::BayerRG12Packed, 64, 16, walked), Errc::not_implemented);
        EXPECT_EQ(attempt(pfnc::BayerRG12p, 60, 16, walked), Errc::not_implemented);
        EXPECT_EQ(attempt(pfnc::BayerRG12p, 64, 15, walked), Errc::not_implemented);
        EXPECT_EQ(attempt(pfnc::BayerRG12p, 64, 16, walked, 2), Errc::not_implemented);
        std::vector<Settings> refused(7, walked);
        refused[0].pixel_format = pfnc::YCbCr422_8;
        refused[1].pixel_format = pfnc::RGB8;
        refused[2].curve = Curve::linear;
        refused[3].gamma = 1.2f;
        refused[4].reverse_x = true;
        refused[5].reverse_y = true;
        refused[6].detail.false_colour = FalseColour::guided;
        for (std::size_t i = 0; i < refused.size(); ++i)
        {
            EXPECT_EQ(attempt(pfnc::BayerRG12p, 64, 16, refused[i]), Errc::not_implemented) << demosaic.device() << " " << i;
        }

        // A gain above a quarter of white - black in samples overflows the fp16 scale; malvar_quad divides by the gain.
        Settings narrow = walked;
        narrow.black = 0.0f;
        narrow.white = 1000.0f / 4095.0f;
        narrow.gains = {249.0f, 1.0f, 1.0f};
        EXPECT_EQ(attempt(pfnc::BayerRG12p, 64, 16, narrow), std::error_code{}) << demosaic.device();
        narrow.gains[0] = 251.0f;
        EXPECT_EQ(attempt(pfnc::BayerRG12p, 64, 16, narrow), Errc::out_of_range) << demosaic.device();
        Settings dark = walked;
        dark.gains[1] = 0.0f;
        std::error_code expected{};
        if (interpolation == Interpolation::malvar_quad)
        {
            expected = Errc::out_of_range;
        }
        EXPECT_EQ(attempt(pfnc::BayerRG12p, 64, 16, dark), expected) << demosaic.device();
    }
}

INSTANTIATE_TEST_SUITE_P(VulkanDemosaic, Walked,
                         testing::Values(Walk{Interpolation::directional, false, {1, 2, 4, 5}, {2, 2}},
                                         Walk{Interpolation::directional, true, {4, 11, 21, 23}, {2, 2}},
                                         Walk{Interpolation::malvar_quad, false, {3, 2, 4, 4}, {2, 2}},
                                         Walk{Interpolation::malvar_quad, true, {11, 12, 18, 20}, {2, 2}}),
                         walk_name);
