#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "kickcam/PixelFormat.h"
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
    fast.quality = Quality::fast;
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
