#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <print>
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

    // None, the median, guided over 5 x 5 then 3 x 3 windows.
    Detail filter_of(int index)
    {
        if (index == 3)
        {
            return {.false_colour = FalseColour::guided, .guided_window = GuidedWindow::three};
        }
        if (index == 2)
        {
            return {.false_colour = FalseColour::guided};
        }
        if (index == 1)
        {
            return {.false_colour = FalseColour::median};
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
            settings.detail = filter_of((i % 4 + i / 4) % 4);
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
            for (int filter = 1; filter <= 3; ++filter)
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
            settings.detail = filter_of(2);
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

TEST(VulkanDemosaic, admits_what_submit_converts)
{
    std::vector<VulkanDemosaic> demosaics = open_devices(CONVERSION_WIDTH, CONVERSION_HEIGHT);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    Settings walked;
    walked.curve = Curve::srgb;
    walked.pixel_format = pfnc::YCbCr601_422_8;
    for (VulkanDemosaic& demosaic : demosaics)
    {
        for (Conversion const& c : conversions())
        {
            std::vector<uint8_t> payload;
            Frame const frame = frame_of(payload, c);
            std::vector<uint8_t> out(std::size_t{3} * c.width * c.height);
            EXPECT_EQ(error_of(demosaic.admits(c.pixel_format, c.width, c.height, c.settings)), error_of(demosaic.convert(frame, c.settings, out)))
                << demosaic.device() << " " << std::hex << c.pixel_format << std::dec << " " << c.width << "x" << c.height;
        }

        // While a conversion runs.
        std::vector<uint8_t> payload = pattern(64 * 16 * 3 / 2);
        std::vector<uint8_t> out(64 * 16 * 2);
        ASSERT_TRUE(demosaic.submit(frame_of(payload, pfnc::BayerRG12p, 64, 16), walked, out));
        for (Interpolation interpolation : {Interpolation::directional, Interpolation::malvar_quad})
        {
            walked.detail.interpolation = interpolation;
            auto const admitted = demosaic.admits(pfnc::BayerRG12p, 64, 16, walked);
            auto const narrow = demosaic.admits(pfnc::BayerRG12p, 60, 16, walked);
            ASSERT_FALSE(narrow);
            if (demosaic.device().starts_with("llvmpipe"))
            {
                EXPECT_EQ(error_of(admitted), Errc::not_implemented);
                EXPECT_EQ(narrow.error().detail, "not on this device");
            }
            if (demosaic.device().contains("890M"))
            {
                EXPECT_TRUE(admitted) << admitted.error().message();
                EXPECT_TRUE(narrow.error().message().ends_with("needs a width multiple of 8)")) << narrow.error().message();
            }
        }
        walked.detail.interpolation = Interpolation::malvar;
        EXPECT_TRUE(demosaic.wait(nanoseconds::max()));
    }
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

    // calibrated: WALKED_MATRIX and WALKED_OFFSETS; median: directional's chroma median.
    Settings walked_settings(Interpolation interpolation, bool calibrated = false, bool median = false)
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
        if (median)
        {
            settings.detail.false_colour = FalseColour::median;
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

    // The inputs of a 12p payload's Bayer pattern: 12p, then its samples in the low bits of 16-bit words, then shifted
    // left by 4 as 16-bit samples.
    std::array<uint32_t, 3> walked_inputs(uint32_t packed)
    {
        if (packed == pfnc::BayerRG12p)
        {
            return {pfnc::BayerRG12p, pfnc::BayerRG12, pfnc::BayerRG16};
        }
        return {pfnc::BayerBG12p, pfnc::BayerBG12, pfnc::BayerBG16};
    }

    std::vector<uint8_t> carried(std::vector<uint8_t> const& packed, uint32_t width, uint32_t height, uint32_t pixel_format)
    {
        Depth const depth = format_of(pixel_format)->depth;
        if (depth == Depth::packed12p)
        {
            return packed;
        }
        std::size_t const line = line_bytes(*format_of(pfnc::BayerRG12p), width);
        std::vector<uint16_t> samples(std::size_t{width} * height);
        for (uint32_t y = 0; y < height; ++y)
        {
            unpack(Depth::packed12p, packed.data() + y * line, width, samples.data() + std::size_t{y} * width);
        }
        if (depth == Depth::bits16)
        {
            for (uint16_t& sample : samples)
            {
                sample = static_cast<uint16_t>(sample << 4);
            }
        }
        return encode(samples, width, depth);
    }

    // Settings of 12-bit samples for them shifted left by 4 as 16-bit samples: black, black offsets and white 16 times
    // larger in samples.
    Settings carried(Settings settings, uint32_t pixel_format)
    {
        if (format_of(pixel_format)->depth != Depth::bits16)
        {
            return settings;
        }
        auto const widened = [](float fraction) { return fraction * 4095.0f * 16.0f / 65535.0f; };
        settings.black = widened(settings.black);
        settings.white = widened(settings.white);
        std::ranges::transform(settings.black_offsets, settings.black_offsets.begin(), widened);
        return settings;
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
        std::array<int, 2> flat;          // luma and chroma of converts_flat_patches_as_the_cpu
        std::array<int, 2> extreme{3, 6}; // the same, calibrated, under the matrix of coefficients near MAX_COEFFICIENT
        bool median{};                    // directional's chroma median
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
        if (info.param.median)
        {
            name += "_median";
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
    Settings const settings = walked_settings(interpolation, GetParam().calibrated, GetParam().median);
    // Two columns of workgroups, the second partly outside; an odd number of quad rows.
    std::array<std::array<uint32_t, 2>, 4> const sizes{{{8, 4}, {40, 6}, {1000, 250}, {WALKED_WIDTH, WALKED_HEIGHT}}};
    for (VulkanDemosaic& demosaic : demosaics)
    {
        for (uint32_t packed : {pfnc::BayerRG12p, pfnc::BayerBG12p})
        {
            Format const format = *format_of(packed);
            for (auto [width, height] : sizes)
            {
                std::vector<uint8_t> const payload = walked_payload(format, width, height, settings);
                std::vector<uint8_t> from_packed;
                for (uint32_t pixel_format : walked_inputs(packed))
                {
                    std::vector<uint8_t> input = carried(payload, width, height, pixel_format);
                    std::vector<uint8_t> out(std::size_t{width} * height * 2);
                    ASSERT_TRUE(demosaic.convert(frame_of(input, pixel_format, width, height), carried(settings, pixel_format), out))
                        << demosaic.device();
                    std::array<int, 4> const largest = differences(out, width, height, settings);
                    for (std::size_t i = 0; i < largest.size(); ++i)
                    {
                        EXPECT_LE(largest[i], GetParam().bounds[i]) << demosaic.device() << " " << std::hex << pixel_format << std::dec << " "
                                                                    << width << "x" << height << " measure " << i;
                    }
                    if (from_packed.empty())
                    {
                        from_packed = out;
                    }
                    EXPECT_TRUE(std::ranges::equal(out, from_packed)) << demosaic.device() << " " << std::hex << pixel_format << std::dec
                                                                      << " " << width << "x" << height;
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
    Settings const walked = walked_settings(interpolation, GetParam().calibrated, GetParam().median);
    std::vector<uint8_t> const packed = walked_payload(*format_of(pfnc::BayerBG12p), width, height, walked);
    for (uint32_t pixel_format : walked_inputs(pfnc::BayerBG12p))
    {
        Format const format = *format_of(pixel_format);
        Settings const settings = carried(walked, pixel_format);
        std::vector<uint8_t> payload = carried(packed, width, height, pixel_format);
        Frame const frame = frame_of(payload, pixel_format, width, height);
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
                Frame moved = frame_of(padded, pixel_format, width, height, 4);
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
        cases = {{WALKED_MATRIX, GetParam().flat}, {{7.5f, -7.25f, 0.75f, -0.5f, 2.0f, -0.5f, 0.25f, -7.75f, 7.5f}, GetParam().extreme}};
    }
    for (VulkanDemosaic& demosaic : demosaics)
    {
        for (uint32_t packed : {pfnc::BayerRG12p, pfnc::BayerBG12p})
        {
            for (std::size_t i = 0; i < cases.size(); ++i)
            {
                Settings walked = walked_settings(interpolation, GetParam().calibrated, GetParam().median);
                walked.matrix = cases[i].matrix;
                std::vector<uint8_t> const packed_payload = payload_of(*format_of(packed), width, height, walked, patches);
                std::vector<uint8_t> from_packed;
                for (uint32_t pixel_format : walked_inputs(packed))
                {
                    Settings const settings = carried(walked, pixel_format);
                    std::vector<uint8_t> payload = carried(packed_payload, width, height, pixel_format);
                    Frame const frame = frame_of(payload, pixel_format, width, height);
                    std::vector<uint8_t> out(std::size_t{width} * height * 2);
                    ASSERT_TRUE(demosaic.convert(frame, settings, out)) << demosaic.device();
                    if (from_packed.empty())
                    {
                        from_packed = out;
                    }
                    EXPECT_TRUE(std::ranges::equal(out, from_packed)) << demosaic.device() << " " << std::hex << pixel_format << std::dec
                                                                      << " matrix " << i;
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
}

TEST_P(Walked, refuses_what_it_does_not_convert)
{
    Interpolation const interpolation = GetParam().interpolation;
    std::vector<VulkanDemosaic> demosaics = walkers(interpolation);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no device runs the interpolation";
    }
    std::vector<uint8_t> payload(64 * 16 * 3);
    std::vector<uint8_t> out(64 * 16 * 3);
    for (VulkanDemosaic& demosaic : demosaics)
    {
        auto attempt = [&](uint32_t pixel_format, uint32_t width, uint32_t height, Settings const& settings, uint16_t padding = 0)
        {
            return error_of(demosaic.convert(frame_of(payload, pixel_format, width, height, padding), settings, out));
        };
        Settings const walked = walked_settings(interpolation, GetParam().calibrated, GetParam().median);
        EXPECT_EQ(attempt(pfnc::BayerRG12p, 64, 16, walked), std::error_code{});
        EXPECT_EQ(attempt(pfnc::BayerRG12p, 64, 16, walked, 4), std::error_code{});
        EXPECT_EQ(attempt(pfnc::BayerRG12, 64, 16, walked), std::error_code{});
        EXPECT_EQ(attempt(pfnc::BayerBG16, 64, 16, walked, 4), std::error_code{});
        EXPECT_EQ(attempt(pfnc::BayerGR12p, 64, 16, walked), Errc::not_implemented);
        EXPECT_EQ(attempt(pfnc::BayerGB12p, 64, 16, walked), Errc::not_implemented);
        EXPECT_EQ(attempt(pfnc::BayerGR16, 64, 16, walked), Errc::not_implemented);
        EXPECT_EQ(attempt(pfnc::BayerRG10, 64, 16, walked), Errc::not_implemented);
        EXPECT_EQ(attempt(pfnc::BayerRG10p, 64, 16, walked), Errc::not_implemented);
        EXPECT_EQ(attempt(pfnc::BayerRG12Packed, 64, 16, walked), Errc::not_implemented);
        EXPECT_EQ(attempt(pfnc::BayerRG12p, 60, 16, walked), Errc::not_implemented);
        EXPECT_EQ(attempt(pfnc::BayerRG12p, 64, 15, walked), Errc::not_implemented);
        EXPECT_EQ(attempt(pfnc::BayerRG12p, 64, 16, walked, 2), Errc::not_implemented);
        EXPECT_EQ(attempt(pfnc::BayerRG16, 64, 16, walked, 2), Errc::not_implemented);
        std::vector<Settings> refused(7, walked);
        refused[0].pixel_format = pfnc::YCbCr422_8;
        refused[1].pixel_format = pfnc::RGB8;
        refused[2].curve = Curve::linear;
        refused[3].gamma = 1.2f;
        refused[4].reverse_x = true;
        refused[5].reverse_y = true;
        refused[6].detail.false_colour = FalseColour::guided;
        Settings median = walked;
        median.detail.false_colour = FalseColour::median;
        std::error_code median_error{};
        if (interpolation == Interpolation::malvar_quad)
        {
            median_error = Errc::not_implemented;
        }
        EXPECT_EQ(attempt(pfnc::BayerRG12p, 64, 16, median), median_error) << demosaic.device();
        for (std::size_t i = 0; i < refused.size(); ++i)
        {
            EXPECT_EQ(attempt(pfnc::BayerRG12p, 64, 16, refused[i]), Errc::not_implemented) << demosaic.device() << " " << i;
        }

        // A gain above 1023 x (white - black) overflows the fp16 scale; malvar_quad divides by the gain.
        Settings narrow = walked;
        narrow.black = 0.0f;
        narrow.white = 1000.0f / 4095.0f;
        narrow.gains = {249.0f, 1.0f, 1.0f};
        EXPECT_EQ(attempt(pfnc::BayerRG12p, 64, 16, narrow), std::error_code{}) << demosaic.device();
        EXPECT_EQ(attempt(pfnc::BayerRG16, 64, 16, carried(narrow, pfnc::BayerRG16)), std::error_code{}) << demosaic.device();
        narrow.gains[0] = 251.0f;
        EXPECT_EQ(attempt(pfnc::BayerRG12p, 64, 16, narrow), Errc::out_of_range) << demosaic.device();
        EXPECT_EQ(attempt(pfnc::BayerRG16, 64, 16, carried(narrow, pfnc::BayerRG16)), Errc::out_of_range) << demosaic.device();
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
                                         Walk{Interpolation::directional, true, {4, 11, 21, 23}, {2, 2}, {3, 7}},
                                         Walk{Interpolation::malvar_quad, false, {3, 2, 4, 4}, {2, 2}},
                                         Walk{Interpolation::malvar_quad, true, {11, 12, 18, 20}, {2, 2}},
                                         Walk{Interpolation::directional, false, {1, 2, 4, 5}, {2, 2}, {3, 6}, true},
                                         Walk{Interpolation::directional, true, {4, 11, 21, 23}, {2, 2}, {3, 7}, true}),
                         walk_name);

// The recorded 12p codes for the smooth image, on the devices they were recorded on, else printed to record them: FNV-1a
// of directional, directional calibrated, malvar_quad, malvar_quad calibrated, directional with its chroma median and
// calibrated, each from BayerRG12p then BayerBG12p.
TEST(VulkanDemosaic, walkers_keep_their_12p_codes)
{
    struct Recorded
    {
        std::string_view device;
        std::array<uint64_t, 12> codes;
    };
    constexpr std::array<Recorded, 2> RECORDED{{
        {"AMD Radeon 890M Graphics (RADV STRIX1)",
         {0xb217edf7fd52d930, 0xac59abafd466cb77, 0xbaa25f5ad79d2922, 0xbe32564a80d3a35c, 0x5e0d486df38a717c, 0xb0b069f8ebc4ff20,
          0xc7afdd3dc63fe34e, 0xe012de70e7b68b08, 0x7343cbf0ac6f1ee4, 0xad2295194087a1bf, 0x6cfc2dcc265d12e2, 0xeee7f7f22a9401d0}},
        {"NVIDIA Thor",
         {0x77be06b8ad52c788, 0x9ee998037174bbdf, 0x87271546ce4b9df4, 0x678dd987d6c1e345, 0xf2859b7a58eee5ad, 0x453bcf40513198d8,
          0x83da44e6853f33e6, 0xf16950e8a7467820, 0x4a9a6ddf61dbbbc7, 0x9f3f56e1b3dc2260, 0x2fbae2f2ce3b9b00, 0x73736363204b1ae5}},
    }};
    for (VulkanDemosaic& demosaic : open_devices(WALKED_WIDTH, WALKED_HEIGHT))
    {
        std::array<uint64_t, 12> codes{};
        bool walks = true;
        for (std::size_t i = 0; i < codes.size() and walks; ++i)
        {
            Interpolation interpolation = Interpolation::directional;
            if (i / 4 == 1)
            {
                interpolation = Interpolation::malvar_quad;
            }
            Settings const settings = walked_settings(interpolation, (i / 2) % 2 == 1, i / 4 == 2);
            uint32_t pixel_format = pfnc::BayerRG12p;
            if (i % 2 == 1)
            {
                pixel_format = pfnc::BayerBG12p;
            }
            std::vector<uint8_t> payload = walked_payload(*format_of(pixel_format), WALKED_WIDTH, WALKED_HEIGHT, settings);
            std::vector<uint8_t> out(std::size_t{WALKED_WIDTH} * WALKED_HEIGHT * 2);
            auto const converted = demosaic.convert(frame_of(payload, pixel_format, WALKED_WIDTH, WALKED_HEIGHT), settings, out);
            if (not converted)
            {
                EXPECT_EQ(converted.error(), Errc::not_implemented) << demosaic.device();
                walks = false;
            }
            codes[i] = 0xcbf29ce484222325ull;
            for (uint8_t byte : out)
            {
                codes[i] = (codes[i] ^ byte) * 0x100000001b3ull;
            }
        }
        if (not walks)
        {
            continue;
        }
        auto const recorded = std::ranges::find(RECORDED, demosaic.device(), &Recorded::device);
        if (recorded == RECORDED.end() or codes != recorded->codes)
        {
            std::print("{}:", demosaic.device());
            for (uint64_t code : codes)
            {
                std::print(" {:#x},", code);
            }
            std::println("");
        }
        if (recorded != RECORDED.end())
        {
            EXPECT_EQ(codes, recorded->codes) << demosaic.device();
        }
    }
}

namespace
{
    // The image through directional, BayerRG12p, identity matrix; median: its chroma median.
    template<typename Image>
    std::vector<uint8_t> directional_of(VulkanDemosaic& demosaic, uint32_t width, uint32_t height, bool median, Image image)
    {
        Settings const settings = walked_settings(Interpolation::directional, false, median);
        std::vector<uint8_t> payload = payload_of(*format_of(pfnc::BayerRG12p), width, height, settings, image);
        std::vector<uint8_t> out(std::size_t{width} * height * 2);
        EXPECT_TRUE(demosaic.convert(frame_of(payload, pfnc::BayerRG12p, width, height), settings, out).has_value());
        return out;
    }
}

// A red stripe one quad row tall on grey, constant along x so that the filter along the row changes nothing: the chroma
// median gives each quad row the median of its own and its two neighbours' chroma without the median, and the same
// luma; two quad rows from the stripe the chroma is the grey's.
TEST(VulkanDemosaic, chroma_median_takes_each_quad_row_the_median_of_three)
{
    constexpr uint32_t width = 64;
    constexpr uint32_t height = 48;
    constexpr uint32_t STRIPE = 12; // quad row
    auto stripe = [](uint32_t, uint32_t y)
    {
        std::array<float, 3> rgb{0.2f, 0.2f, 0.2f};
        if (y / 2 == STRIPE)
        {
            rgb = {0.6f, 0.1f, 0.1f};
        }
        return rgb;
    };
    for (VulkanDemosaic& demosaic : walkers(Interpolation::directional))
    {
        std::vector<uint8_t> const plain = directional_of(demosaic, width, height, false, stripe);
        std::vector<uint8_t> const median = directional_of(demosaic, width, height, true, stripe);
        auto chroma = [&](std::vector<uint8_t> const& image, uint32_t quad, uint32_t x, uint32_t c)
        { return static_cast<int>(image[2 * ((2 * quad) * width + x) + 1 + 2 * c]); };
        for (uint32_t quad = 2; quad + 2 < height / 2; ++quad)
        {
            for (uint32_t x = 8; x + 8 < width; x += 2)
            {
                for (uint32_t row = 2 * quad; row < 2 * quad + 2; ++row)
                {
                    for (uint32_t i : {0u, 2u})
                    {
                        std::size_t const at = 2 * (std::size_t{row} * width + x) + i;
                        ASSERT_EQ(median[at], plain[at]) << demosaic.device() << " luma at " << x + i / 2 << ", " << row;
                    }
                }
                for (uint32_t c = 0; c < 2; ++c)
                {
                    std::array<int, 3> around{chroma(plain, quad - 1, x, c), chroma(plain, quad, x, c), chroma(plain, quad + 1, x, c)};
                    std::ranges::sort(around);
                    ASSERT_EQ(chroma(median, quad, x, c), around[1]) << demosaic.device() << " quad row " << quad << ", x " << x;
                    if (quad + 2 <= STRIPE or quad >= STRIPE + 2)
                    {
                        ASSERT_NEAR(chroma(median, quad, x, c), 128, 1) << demosaic.device() << " quad row " << quad;
                    }
                }
            }
        }
        EXPECT_GE(std::abs(chroma(median, STRIPE, 32, 1) - chroma(plain, STRIPE, 32, 1)), 8) << demosaic.device();
    }
}

// A dark grey line 1 pixel wide at 45 degrees on light grey: the green between the line's red and blue samples stays
// as dark as they are, so the line keeps its grey. Clamped to the four greens around alone, its green tint
// (256 - Cb - Cr) reaches 20 on the Radeon 890M, 8 with the diagonals' bound.
TEST(VulkanDemosaic, green_keeps_off_a_thin_dark_diagonal)
{
    constexpr uint32_t width = 64;
    constexpr uint32_t height = 48;
    auto line = [](uint32_t x, uint32_t y)
    {
        float v = 0.6f;
        if (x == y + 4)
        {
            v = 0.02f;
        }
        return std::array<float, 3>{v, v, v};
    };
    for (VulkanDemosaic& demosaic : walkers(Interpolation::directional))
    {
        std::vector<uint8_t> const out = directional_of(demosaic, width, height, false, line);
        for (uint32_t y = 6; y + 6 < height; ++y)
        {
            for (uint32_t x = 6; x + 6 < width; x += 2)
            {
                std::size_t const at = 2 * (std::size_t{y} * width + x);
                int const tint = 256 - out[at + 1] - out[at + 3];
                EXPECT_LE(tint, 12) << demosaic.device() << " at " << x << ", " << y;
                if (x + 4 < y + 4 or x > y + 8)
                {
                    EXPECT_NEAR(out[at + 1], 128, 1) << demosaic.device() << " at " << x << ", " << y;
                    EXPECT_NEAR(out[at + 3], 128, 1) << demosaic.device() << " at " << x << ", " << y;
                }
            }
        }
    }
}
