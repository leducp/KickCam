#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <span>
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

TEST(VulkanDemosaic, every_interpolation_matches_the_cpu_exactly)
{
    std::vector<VulkanDemosaic> demosaics = open_devices(100, 90);
    if (demosaics.empty())
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    std::vector<Settings> const settings = combinations();
    std::vector<uint8_t> large = pattern(100 * 90);
    std::vector<uint8_t> large_packed = pattern(150 * 90);
    std::vector<uint8_t> large_wide = pattern((200 + 3) * 90);
    std::vector<uint8_t> large_pairs = pattern(150 * 90);
    std::vector<uint8_t> least = pattern(4 * 3);
    for (VulkanDemosaic& demosaic : demosaics)
    {
        // Smallest first: mlri's buffer then grows.
        // Large frames have tiles away from the edges.
        std::vector<Frame> frames{frame_of(least, pfnc::BayerBG8, 4, 3), frame_of(large, pfnc::BayerGR8, 100, 90),
                                  frame_of(large_packed, pfnc::BayerRG12p, 100, 90), frame_of(large_wide, pfnc::BayerGB12, 100, 90, 3),
                                  frame_of(large_pairs, pfnc::BayerBG12Packed, 100, 90)};
        std::vector<std::vector<uint8_t>> payloads;
        payloads.reserve(BAYER.size());
        for (uint32_t pixel_format : BAYER)
        {
            Format const format = *format_of(pixel_format);
            uint32_t const width = WIDTH / alignment(format.depth) * alignment(format.depth);
            payloads.push_back(pattern((line_bytes(format, width) + 3) * HEIGHT));
            frames.push_back(frame_of(payloads.back(), pixel_format, width, HEIGHT, 3));
        }
        for (Interpolation interpolation : {Interpolation::malvar, Interpolation::gbtf, Interpolation::mlri})
        {
            for (Frame const& frame : frames)
            {
                for (std::size_t i = 0; i < settings.size(); ++i)
                {
                    Settings s = settings[i];
                    s.detail.interpolation = interpolation;
                    std::vector<uint8_t> out(std::size_t{frame.width} * frame.height * 3);
                    ASSERT_TRUE(demosaic.convert(frame, s, out)) << demosaic.device();
                    ASSERT_EQ(out, on_cpu(frame, s)) << demosaic.device() << " " << static_cast<int>(interpolation) << " " << std::hex
                                                     << frame.pixel_format << std::dec << " " << frame.width << " combination " << i;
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
            Frame const frame = frame_of(payload, pfnc::BayerGR12, width, height);
            for (int filter = 1; filter <= MAX_MEDIAN_PASSES + 2; ++filter)
            {
                for (Interpolation interpolation : {Interpolation::malvar, Interpolation::gbtf, Interpolation::mlri})
                {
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
                    ASSERT_EQ(out, on_cpu(frame, settings)) << demosaic.device() << " " << width << "x" << height << " filter "
                                                            << filter << " " << static_cast<int>(interpolation);
                }
            }
        }
    }
}

TEST(VulkanDemosaic, matches_the_cpu_exactly_for_every_input_and_output)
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
            std::size_t step = 1;
            if (format.layout == Layout::bayer)
            {
                step = 5;
            }
            for (std::size_t i = 0; i < settings.size(); i += step)
            {
                std::vector<uint32_t> outputs{settings[i].pixel_format};
                outputs.insert(outputs.end(), YCBCR.begin(), YCBCR.end());
                for (uint32_t output : outputs)
                {
                    Settings converted = settings[i];
                    converted.pixel_format = output;
                    std::vector<uint8_t> out(*image_bytes(output, width, height));
                    ASSERT_TRUE(demosaic.convert(frame, converted, out));
                    ASSERT_EQ(out, on_cpu(frame, converted)) << demosaic.device() << " " << std::hex << pixel_format << " to " << output
                                                             << std::dec << " combination " << i;
                }
            }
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
        GTEST_SKIP() << "no NvBufSurface: built without nvbufsurface.h, or the allocation failed";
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
            EXPECT_EQ(out, on_cpu(frame, settings)) << demosaic.device() << " " << static_cast<int>(interpolation);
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
            EXPECT_GT(probes[static_cast<std::size_t>(Stage::load)], 0u) << demosaic.device();
            EXPECT_GT(probes[static_cast<std::size_t>(Stage::filter_fits)], 0u) << demosaic.device();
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
        settings.detail = detail_of(Quality::high);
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
        EXPECT_EQ(out, on_cpu(frame, settings)) << demosaic.device();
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
