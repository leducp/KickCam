#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "kickcam/PixelFormat.h"
#include "kickcam/processing/Demosaic.h"
#include "kickcam/processing/Selector.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::processing;

namespace
{
    // Bayer frames through a growth and back, each as the CPU converts it.
    void expect_as_the_cpu(Selector& selector)
    {
        for (auto [width, height] : {std::pair{8u, 6u}, std::pair{40u, 22u}, std::pair{8u, 6u}})
        {
            std::vector<uint8_t> payload = pattern(std::size_t{width} * height);
            Frame const frame = frame_of(payload, pfnc::BayerGB8, width, height);
            std::vector<uint8_t> expected(std::size_t{width} * height * 3);
            ASSERT_TRUE(Demosaic{width}.convert(frame, Settings{}, expected));

            auto image = selector.convert(frame, Settings{});
            ASSERT_TRUE(image);
            EXPECT_TRUE(std::ranges::equal(*image, expected));
            std::vector<uint8_t> out(expected.size());
            ASSERT_TRUE(selector.convert(frame, Settings{}, out));
            EXPECT_EQ(out, expected);
        }
    }
}

TEST(Selector, vulkan_converts_as_the_cpu_and_refuses_jpeg)
{
    auto selector = Selector::create(Backend::vulkan, 8, 6);
    if (not selector)
    {
        EXPECT_EQ(selector.error(), Errc::not_available);
        GTEST_SKIP() << "no Vulkan device";
    }
    EXPECT_TRUE(selector->name().starts_with("Vulkan, ")) << selector->name();
    expect_as_the_cpu(*selector);

    std::vector<uint8_t> jpeg = pattern(64);
    EXPECT_EQ(error_of(selector->convert(frame_of(jpeg, pfnc::JPEG, 8, 6), Settings{})), Errc::not_implemented);
}

TEST(Selector, automatic_takes_vulkan_and_sends_jpeg_to_the_cpu)
{
    auto selector = Selector::create(Backend::automatic, 8, 6);
    ASSERT_TRUE(selector);
    if (selector->name() == "CPU")
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    expect_as_the_cpu(*selector);

    // Not a JPEG stream: the CPU fails to decode it, where Vulkan refuses JPEG.
    std::vector<uint8_t> jpeg = pattern(64);
    Frame const frame = frame_of(jpeg, pfnc::JPEG, 8, 6);
    std::vector<uint8_t> out(8 * 6 * 3);
    EXPECT_EQ(error_of(selector->convert(frame, Settings{}, out)), error_of(Demosaic{8}.convert(frame, Settings{}, out)));
}
