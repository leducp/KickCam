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
    // More than 65535 workgroups along y, the limit of RADV and lavapipe.
    constexpr uint32_t TALL = 16 * 65535 + 1;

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

TEST(Selector, vulkan_converts_as_the_cpu_runs_bilinear_as_malvar_and_refuses_jpeg)
{
    auto selector = Selector::create(Backend::vulkan, 40, 22);
    if (not selector)
    {
        EXPECT_EQ(selector.error(), Errc::not_available);
        GTEST_SKIP() << "no Vulkan device";
    }
    EXPECT_TRUE(selector->name().starts_with("Vulkan, ")) << selector->name();
    expect_as_the_cpu(*selector);

    std::vector<uint8_t> jpeg = pattern(64);
    EXPECT_EQ(error_of(selector->convert(frame_of(jpeg, pfnc::JPEG, 8, 6), Settings{})), Errc::not_implemented);
    std::vector<uint8_t> payload = pattern(8 * 6);
    Frame const bayer = frame_of(payload, pfnc::BayerGB8, 8, 6);
    Settings bilinear;
    bilinear.detail.interpolation = Interpolation::bilinear;
    std::vector<uint8_t> malvar(8 * 6 * 3);
    ASSERT_TRUE(Demosaic{8}.convert(bayer, Settings{}, malvar));
    auto image = selector->convert(bayer, bilinear);
    ASSERT_TRUE(image);
    EXPECT_TRUE(std::ranges::equal(*image, malvar));
}

TEST(Selector, automatic_takes_vulkan_and_sends_jpeg_to_the_cpu)
{
    auto selector = Selector::create(Backend::automatic, 40, 22);
    ASSERT_TRUE(selector);
    EXPECT_FALSE(selector->name().contains("llvmpipe")) << selector->name();
    if (selector->name() == "CPU")
    {
        GTEST_SKIP() << "no Vulkan GPU";
    }
    expect_as_the_cpu(*selector);

    std::vector<uint8_t> jpeg = pattern(64);
    Frame const frame = frame_of(jpeg, pfnc::JPEG, 8, 6);
    std::vector<uint8_t> out(8 * 6 * 3);
    EXPECT_EQ(error_of(selector->convert(frame, Settings{}, out)), error_of(Demosaic{8}.convert(frame, Settings{}, out)));
}

TEST(Selector, vulkan_refuses_a_frame_past_its_maximum_and_keeps_converting)
{
    auto selector = Selector::create(Backend::vulkan, 40, 22);
    if (not selector)
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    std::vector<uint8_t> tall = pattern(std::size_t{4} * 23);
    EXPECT_EQ(error_of(selector->convert(frame_of(tall, pfnc::BayerGB8, 4, 23), Settings{})), Errc::out_of_range);
    EXPECT_TRUE(selector->name().starts_with("Vulkan, ")) << selector->name();
    expect_as_the_cpu(*selector);
}

TEST(Selector, automatic_takes_the_cpu_for_a_maximum_beyond_the_device)
{
    if (Selector::create(Backend::automatic, 8, 6)->name() == "CPU")
    {
        GTEST_SKIP() << "no Vulkan GPU";
    }
    EXPECT_EQ(error_of(Selector::create(Backend::vulkan, 4, TALL)), Errc::out_of_range);
    auto selector = Selector::create(Backend::automatic, 40, TALL);
    ASSERT_TRUE(selector);
    EXPECT_EQ(selector->name(), "CPU");
    std::vector<uint8_t> tall = pattern(std::size_t{4} * TALL);
    Frame const frame = frame_of(tall, pfnc::BayerGB8, 4, TALL);
    std::vector<uint8_t> expected(std::size_t{4} * TALL * 3);
    ASSERT_TRUE(Demosaic{4}.convert(frame, Settings{}, expected));
    auto image = selector->convert(frame, Settings{});
    ASSERT_TRUE(image);
    EXPECT_TRUE(std::ranges::equal(*image, expected));
    expect_as_the_cpu(*selector);
}

TEST(Selector, vulkan_reads_a_pinned_frame_in_place)
{
    auto selector = Selector::create(Backend::vulkan, 40, 22);
    if (not selector)
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    // Padded rows past the 3 * 40 * 22 staging bytes: only a frame read in place converts.
    constexpr uint16_t PADDING = 100;
    std::vector<uint8_t> payload = pattern(std::size_t{40 + PADDING} * 22);
    Frame const frame = frame_of(payload, pfnc::BayerGB8, 40, 22, PADDING);
    EXPECT_EQ(error_of(selector->convert(frame, Settings{})), Errc::out_of_range);
    if (auto pinned = selector->pin(payload); not pinned)
    {
        EXPECT_EQ(pinned.error(), Errc::not_implemented);
        GTEST_SKIP() << "the device does not import host memory";
    }
    std::vector<uint8_t> expected(std::size_t{40} * 22 * 3);
    ASSERT_TRUE(Demosaic{40}.convert(frame, Settings{}, expected));
    auto image = selector->convert(frame, Settings{});
    ASSERT_TRUE(image);
    EXPECT_TRUE(std::ranges::equal(*image, expected));

    selector->unpin(payload);
    EXPECT_EQ(error_of(selector->convert(frame, Settings{})), Errc::out_of_range);
    expect_as_the_cpu(*selector);
}
