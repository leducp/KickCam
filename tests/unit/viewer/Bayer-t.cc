#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "kickcam/PixelFormat.h"
#include "kickcam/processing/Demosaic.h"
#include "Bayer.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::viewer;

TEST(Bayer, cpu_converts_as_demosaic_through_settings_and_size_changes)
{
    auto bayer = Bayer::create(Backend::cpu);
    ASSERT_TRUE(bayer);
    EXPECT_EQ((*bayer)->backend(), "CPU");

    processing::Settings fast;
    fast.quality = processing::Quality::fast;
    processing::Settings dark;
    dark.black = 0.2f;
    dark.curve = processing::Curve::srgb;
    struct Case
    {
        uint32_t width;
        uint32_t height;
        processing::Settings settings;
    };
    for (Case const& c : {Case{8, 6, {}}, Case{8, 6, fast}, Case{16, 10, fast}, Case{16, 10, dark}, Case{8, 6, {}}})
    {
        std::vector<uint8_t> payload = pattern(std::size_t{c.width} * c.height);
        Frame const frame = frame_of(payload, pfnc::BayerRG8, c.width, c.height);
        std::vector<uint8_t> expected(std::size_t{c.width} * c.height * 3);
        ASSERT_TRUE(processing::Demosaic{c.width}.convert(frame, c.settings, expected));
        auto image = (*bayer)->convert(frame, c.settings);
        ASSERT_TRUE(image);
        EXPECT_TRUE(std::ranges::equal(*image, expected));
    }
}

// kickcam_unit builds Bayer.cc without KICKCAM_VULKAN.
TEST(Bayer, vulkan_fails_without_it_and_automatic_takes_the_cpu)
{
    EXPECT_FALSE(Bayer::create(Backend::vulkan));
    auto bayer = Bayer::create(Backend::automatic);
    ASSERT_TRUE(bayer);
    EXPECT_EQ((*bayer)->backend(), "CPU");
}
