#include <gtest/gtest.h>

#include <algorithm>
#include <utility>
#include <vector>

#include "kickcam/PixelFormat.h"
#include "kickcam/duration.h"
#include "kickcam/processing/Demosaic.h"
#include "kickcam/processing/Format.h"
#include "kickcam/processing/Selector.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::processing;

TEST(Selector, cpu_converts_as_demosaic_through_settings_depth_and_size_changes)
{
    auto selector = Selector::create(Backend::cpu, 16, 10);
    ASSERT_TRUE(selector);
    EXPECT_EQ(selector->name(), "CPU");

    Settings fast;
    fast.detail.interpolation = Interpolation::bilinear;
    Settings dark;
    dark.black = 0.2f;
    dark.curve = Curve::srgb;
    dark.pixel_format = pfnc::YCbCr422_8;
    struct Case
    {
        uint32_t pixel_format;
        uint32_t width;
        uint32_t height;
        Settings settings;
    };
    for (Case const& c : {Case{pfnc::BayerRG8, 8, 6, {}}, Case{pfnc::BayerRG8, 8, 6, fast}, Case{pfnc::BayerRG12Packed, 8, 6, fast},
                          Case{pfnc::BayerRG12Packed, 16, 10, fast}, Case{pfnc::BayerRG12Packed, 16, 10, dark},
                          Case{pfnc::BayerRG8, 8, 6, {}}})
    {
        std::vector<uint8_t> payload = pattern(line_bytes(*format_of(c.pixel_format), c.width) * c.height);
        Frame const frame = frame_of(payload, c.pixel_format, c.width, c.height);
        std::vector<uint8_t> expected(*image_bytes(c.settings.pixel_format, c.width, c.height));
        ASSERT_TRUE(Demosaic{c.width}.convert(frame, c.settings, expected));

        auto image = selector->convert(frame, c.settings);
        ASSERT_TRUE(image);
        EXPECT_TRUE(std::ranges::equal(*image, expected));
        std::vector<uint8_t> out(expected.size());
        ASSERT_TRUE(selector->convert(frame, c.settings, out));
        EXPECT_EQ(out, expected);
    }
}

TEST(Selector, grows_up_to_its_maximum_size_and_refuses_larger_frames)
{
    auto selector = Selector::create(Backend::cpu, 16, 10);
    ASSERT_TRUE(selector);
    std::vector<uint8_t> payload = pattern(17 * 11);
    ASSERT_TRUE(selector->convert(frame_of(payload, pfnc::BayerRG8, 8, 6), Settings{}));
    auto image = selector->convert(frame_of(payload, pfnc::BayerRG8, 16, 10), Settings{});
    ASSERT_TRUE(image);
    uint8_t const* const storage = image->data();

    EXPECT_EQ(error_of(selector->convert(frame_of(payload, pfnc::BayerRG8, 18, 10), Settings{})), Errc::out_of_range);
    EXPECT_EQ(error_of(selector->convert(frame_of(payload, pfnc::BayerRG8, 16, 11), Settings{})), Errc::out_of_range);
    std::vector<uint8_t> out(18 * 10 * 3);
    EXPECT_EQ(error_of(selector->convert(frame_of(payload, pfnc::BayerRG8, 18, 10), Settings{}, out)), Errc::out_of_range);
    image = selector->convert(frame_of(payload, pfnc::BayerRG8, 16, 10), Settings{});
    ASSERT_TRUE(image);
    EXPECT_EQ(image->data(), storage);
}

TEST(Selector, passes_a_frame_in_the_output_format_through_unchanged)
{
    auto selector = Selector::create(Backend::cpu, 16, 10);
    ASSERT_TRUE(selector);
    for (auto [input, output] : {std::pair{pfnc::YUV422_8, pfnc::YCbCr422_8}, std::pair{pfnc::YCbCr601_422_8, pfnc::YCbCr601_422_8},
                                 std::pair{pfnc::BayerBG16, pfnc::BayerBG16}, std::pair{pfnc::BayerRG12p, pfnc::BayerRG12p},
                                 std::pair{pfnc::RGB8, pfnc::RGB8}})
    {
        SCOPED_TRACE(testing::Message() << std::hex << input);
        std::size_t const line = line_bytes(*format_of(input), 16);
        std::vector<uint8_t> payload = pattern(line * 10);
        Frame const frame = frame_of(payload, input, 16, 10);
        Settings settings;
        settings.detail.interpolation = Interpolation::bilinear;
        settings.pixel_format = output;

        auto image = selector->convert(frame, settings);
        ASSERT_TRUE(image);
        EXPECT_EQ(image->data(), payload.data());
        EXPECT_EQ(image->size(), payload.size());
        std::vector<uint8_t> out(payload.size());
        ASSERT_TRUE(selector->convert(frame, settings, out));
        EXPECT_EQ(out, payload);

        std::vector<uint8_t> padded;
        for (std::size_t y = 0; y < 10; ++y)
        {
            padded.insert(padded.end(), payload.begin() + static_cast<std::ptrdiff_t>(y * line),
                          payload.begin() + static_cast<std::ptrdiff_t>((y + 1) * line));
            padded.insert(padded.end(), 6, 0xEE);
        }
        image = selector->convert(frame_of(padded, input, 16, 10, 6), settings);
        ASSERT_TRUE(image);
        EXPECT_TRUE(std::ranges::equal(*image, payload));

        std::vector<uint8_t> small(payload.size() - 1);
        EXPECT_EQ(error_of(selector->convert(frame, settings, small)), Errc::out_of_range);
        std::vector<uint8_t> large = pattern(line_bytes(*format_of(input), 18) * 10);
        EXPECT_EQ(error_of(selector->convert(frame_of(large, input, 18, 10), settings)), Errc::out_of_range);
    }
}

TEST(Selector, passes_no_odd_width_or_scaled_yuv_through)
{
    auto selector = Selector::create(Backend::cpu, 16, 10);
    ASSERT_TRUE(selector);
    std::vector<uint8_t> payload = pattern(line_bytes(*format_of(pfnc::YUV422_8), 16) * 10);
    Settings settings;
    settings.pixel_format = pfnc::YCbCr422_8;
    std::vector<uint8_t> out(payload.size());

    Frame const odd = frame_of(payload, pfnc::YUV422_8, 15, 10);
    EXPECT_EQ(error_of(selector->convert(odd, settings)), Errc::out_of_range);
    EXPECT_EQ(error_of(selector->convert(odd, settings, out)), Errc::out_of_range);

    settings.scale = Scale::half;
    Frame const even = frame_of(payload, pfnc::YUV422_8, 16, 10);
    EXPECT_EQ(error_of(selector->convert(even, settings)), Errc::not_implemented);
    EXPECT_EQ(error_of(selector->convert(even, settings, out)), Errc::not_implemented);
}

TEST(Selector, converts_a_frame_in_the_output_format_that_settings_change)
{
    auto selector = Selector::create(Backend::cpu, 16, 10);
    ASSERT_TRUE(selector);
    Settings mirrored;
    mirrored.reverse_x = true;
    mirrored.pixel_format = pfnc::YCbCr422_8;
    Settings flipped;
    flipped.reverse_y = true;
    flipped.pixel_format = pfnc::YCbCr422_8;
    Settings gained;
    gained.gains = {2.0f, 1.0f, 1.0f};
    Settings curved;
    curved.curve = Curve::srgb;
    Settings full_range;
    full_range.pixel_format = pfnc::YCbCr422_8;
    struct Case
    {
        uint32_t pixel_format;
        Settings settings;
    };
    for (Case const& c : {Case{pfnc::YUV422_8, mirrored}, Case{pfnc::YUV422_8, flipped}, Case{pfnc::RGB8, gained},
                          Case{pfnc::RGB8, curved}, Case{pfnc::YCbCr601_422_8, full_range}})
    {
        SCOPED_TRACE(testing::Message() << std::hex << c.pixel_format);
        std::vector<uint8_t> payload = pattern(line_bytes(*format_of(c.pixel_format), 16) * 10);
        Frame const frame = frame_of(payload, c.pixel_format, 16, 10);
        std::vector<uint8_t> expected(*image_bytes(c.settings.pixel_format, 16, 10));
        ASSERT_TRUE(Demosaic{16}.convert(frame, c.settings, expected));
        EXPECT_NE(expected, payload);

        auto image = selector->convert(frame, c.settings);
        ASSERT_TRUE(image);
        EXPECT_TRUE(std::ranges::equal(*image, expected));
    }
    std::vector<uint8_t> bayer = pattern(16 * 10);
    Settings raw;
    raw.pixel_format = pfnc::BayerRG8;
    raw.reverse_x = true;
    EXPECT_EQ(error_of(selector->convert(frame_of(bayer, pfnc::BayerRG8, 16, 10), raw)), Errc::not_implemented);
}

TEST(Selector, pins_nothing_on_the_cpu)
{
    auto selector = Selector::create(Backend::cpu, 16, 10);
    ASSERT_TRUE(selector);
    std::vector<uint8_t> payload = pattern(16 * 10);
    ASSERT_TRUE(selector->pin(payload));
    Frame const frame = frame_of(payload, pfnc::BayerRG8, 16, 10);
    std::vector<uint8_t> expected(16 * 10 * 3);
    ASSERT_TRUE(Demosaic{16}.convert(frame, Settings{}, expected));
    auto image = selector->convert(frame, Settings{});
    ASSERT_TRUE(image);
    EXPECT_TRUE(std::ranges::equal(*image, expected));
    selector->unpin(payload);
}

TEST(Selector, cpu_submit_converts_and_wait_returns_at_once)
{
    auto selector = Selector::create(Backend::cpu, 16, 10);
    ASSERT_TRUE(selector);
    std::vector<uint8_t> payload = pattern(16 * 10);
    Frame const frame = frame_of(payload, pfnc::BayerRG8, 16, 10);
    std::vector<uint8_t> expected(16 * 10 * 3);
    ASSERT_TRUE(Demosaic{16}.convert(frame, Settings{}, expected));

    std::vector<uint8_t> out(expected.size());
    ASSERT_TRUE(selector->submit(frame, Settings{}, out));
    EXPECT_EQ(out, expected);
    auto completion = selector->wait(0ns);
    ASSERT_TRUE(completion);
    EXPECT_FALSE(completion->source_pinned);
    EXPECT_FALSE(completion->target_pinned);

    auto image = selector->submit(frame, Settings{});
    ASSERT_TRUE(image);
    ASSERT_TRUE(selector->wait(0ns));
    EXPECT_TRUE(std::ranges::equal(*image, expected));

    Settings raw;
    raw.pixel_format = pfnc::BayerRG8;
    image = selector->submit(frame, raw);
    ASSERT_TRUE(image);
    EXPECT_EQ(image->data(), payload.data());
    ASSERT_TRUE(selector->wait(0ns));

    std::vector<uint8_t> small(expected.size() - 1);
    EXPECT_EQ(error_of(selector->submit(frame, raw, std::span{small}.first(16 * 10 - 1))), Errc::out_of_range);
    EXPECT_EQ(error_of(selector->submit(frame_of(payload, pfnc::BayerRG8, 18, 10), Settings{})), Errc::out_of_range);
    ASSERT_TRUE(selector->submit(frame, Settings{}, out));
    ASSERT_TRUE(selector->wait(0ns));
}

TEST(Selector, cpu_admits_what_it_converts)
{
    auto selector = Selector::create(Backend::cpu, CONVERSION_WIDTH, CONVERSION_HEIGHT);
    ASSERT_TRUE(selector);
    for (Conversion const& c : conversions())
    {
        std::vector<uint8_t> payload;
        Frame const frame = frame_of(payload, c);
        std::vector<uint8_t> out(std::size_t{3} * c.width * c.height);
        EXPECT_EQ(error_of(selector->admits(c.pixel_format, c.width, c.height, c.settings)), error_of(selector->convert(frame, c.settings, out)))
            << std::hex << c.pixel_format << std::dec << " " << c.width << "x" << c.height;
    }
}

TEST(SelectorDeathTest, one_conversion_at_a_time)
{
    auto selector = Selector::create(Backend::cpu, 16, 10);
    ASSERT_TRUE(selector);
    std::vector<uint8_t> payload = pattern(16 * 10);
    Frame const frame = frame_of(payload, pfnc::BayerRG8, 16, 10);
    ASSERT_TRUE(selector->submit(frame, Settings{}));
    EXPECT_DEBUG_DEATH(static_cast<void>(selector->submit(frame, Settings{})), "");
}

TEST(SelectorDeathTest, dimensions_must_be_positive)
{
    EXPECT_DEBUG_DEATH(static_cast<void>(Selector::create(Backend::cpu, 0, 6)), "");
    EXPECT_DEBUG_DEATH(static_cast<void>(Selector::create(Backend::cpu, 8, 0)), "");
}

#ifndef KICKCAM_VULKAN
TEST(Selector, without_vulkan_automatic_is_the_cpu_and_vulkan_fails)
{
    EXPECT_EQ(error_of(Selector::create(Backend::vulkan, 8, 6)), Errc::not_implemented);
    auto selector = Selector::create(Backend::automatic, 8, 6);
    ASSERT_TRUE(selector);
    EXPECT_EQ(selector->name(), "CPU");
}
#endif
