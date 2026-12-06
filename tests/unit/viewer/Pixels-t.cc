#include <gtest/gtest.h>

#include <array>
#include <vector>

#include "kickcam/PixelFormat.h"
#include "Pixels.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::viewer;
using processing::Depth;
using processing::Layout;

TEST(Pixels, gamma_encoded)
{
    EXPECT_TRUE(gamma_encoded(Layout::yuyv));
    EXPECT_TRUE(gamma_encoded(Layout::uyvy));
    EXPECT_TRUE(gamma_encoded(Layout::jpeg));
    EXPECT_FALSE(gamma_encoded(Layout::mono));
    EXPECT_FALSE(gamma_encoded(Layout::rgb));
    EXPECT_FALSE(gamma_encoded(Layout::bayer));
}

TEST(Pixels, mean_level_is_a_fraction_of_full_scale)
{
    struct Case
    {
        uint32_t pixel_format;
        Depth depth;
        uint16_t sample;
    };
    for (Case const& c : {Case{pfnc::BayerBG8, Depth::bits8, 51}, Case{pfnc::BayerBG12, Depth::bits12, 819},
                          Case{pfnc::BayerBG12Packed, Depth::packed12, 819}, Case{pfnc::BayerBG10, Depth::bits10, 205},
                          Case{pfnc::BayerBG16, Depth::bits16, 13107}, Case{pfnc::Mono12, Depth::bits12, 819}})
    {
        std::vector<uint8_t> payload = encode(std::vector<uint16_t>(16 * 16, c.sample), 16, c.depth);
        auto level = mean_level(frame_of(payload, c.pixel_format, 16, 16));
        ASSERT_TRUE(level);
        EXPECT_NEAR(*level, 0.2, 1e-3);
    }
    std::vector<uint8_t> rgb(16 * 16 * 3, 51);
    EXPECT_NEAR(*mean_level(frame_of(rgb, pfnc::RGB8, 16, 16)), 0.2, 1e-3);
    std::vector<uint8_t> short_payload(3);
    EXPECT_EQ(mean_level(frame_of(short_payload, pfnc::Mono8, 2, 2)).error(), Errc::out_of_range);
    EXPECT_EQ(mean_level(frame_of(short_payload, pfnc::YCbCr420_8_YY_CbCr_Semiplanar, 1, 1)).error(), Errc::not_implemented);
}

TEST(Pixels, mean_level_of_yuv_is_luma)
{
    // Luma at 51, chroma at its extremes.
    std::vector<uint8_t> yuyv;
    std::vector<uint8_t> uyvy;
    for (int pair = 0; pair < 16 * 16 / 2; ++pair)
    {
        yuyv.insert(yuyv.end(), {51, 0, 51, 255});
        uyvy.insert(uyvy.end(), {0, 51, 255, 51});
    }
    EXPECT_NEAR(*mean_level(frame_of(yuyv, pfnc::YUV422_8, 16, 16)), 0.2, 1e-3);
    EXPECT_NEAR(*mean_level(frame_of(uyvy, pfnc::YUV422_8_UYVY, 16, 16)), 0.2, 1e-3);
}

TEST(Pixels, mean_level_of_depth_or_jpeg_is_not_implemented)
{
    std::vector<uint8_t> payload(8);
    EXPECT_EQ(mean_level(frame_of(payload, pfnc::Coord3D_C16, 2, 2)).error(), Errc::not_implemented);
    EXPECT_EQ(mean_level(frame_of(payload, pfnc::JPEG, 2, 2)).error(), Errc::not_implemented);
}

TEST(Pixels, depth_colour_goes_from_blue_to_red)
{
    using Rgb = std::array<uint8_t, 3>;
    EXPECT_EQ(depth_colour(0.0), (Rgb{0, 0, 128}));
    EXPECT_EQ(depth_colour(0.125), (Rgb{0, 0, 255}));
    EXPECT_EQ(depth_colour(0.25), (Rgb{0, 128, 255}));
    EXPECT_EQ(depth_colour(0.5), (Rgb{128, 255, 128}));
    EXPECT_EQ(depth_colour(0.875), (Rgb{255, 0, 0}));
    EXPECT_EQ(depth_colour(1.0), (Rgb{128, 0, 0}));
    EXPECT_EQ(depth_colour(-1.0), depth_colour(0.0));
    EXPECT_EQ(depth_colour(2.0), depth_colour(1.0));
}

TEST(Pixels, crop_views_the_region_from_even_coordinates)
{
    // BayerBG8, 8x4: the region starts on an odd pixel and runs past the image.
    std::vector<uint8_t> payload = pattern(8 * 4);
    Frame const frame = frame_of(payload, pfnc::BayerBG8, 8, 4);
    auto cropped = crop(frame, {3, 1, 4, 9});
    ASSERT_TRUE(cropped);
    EXPECT_EQ(cropped->width, 5u);
    EXPECT_EQ(cropped->height, 4u);
    EXPECT_EQ(cropped->padding_x, 3);
    EXPECT_EQ(cropped->buffer.data(), payload.data() + 2);
    EXPECT_EQ(cropped->size, payload.size() - 2);
    EXPECT_EQ(cropped->pixel_format, pfnc::BayerBG8);

    EXPECT_EQ(crop(frame, {8, 0, 4, 2}).error(), Errc::out_of_range);
    EXPECT_EQ(crop(frame, {0, 0, 0, 2}).error(), Errc::out_of_range);
    EXPECT_EQ(crop(frame_of(payload, pfnc::YCbCr420_8_YY_CbCr_Semiplanar, 4, 4), {0, 0, 2, 2}).error(), Errc::not_implemented);
    EXPECT_EQ(crop(frame_of(payload, pfnc::JPEG, 4, 4), {0, 0, 2, 2}).error(), Errc::not_implemented);
}

TEST(Pixels, crop_counts_bytes_as_the_depth_lays_them_out)
{
    // BayerRG12Packed, 8x2 with 2 bytes of padding: 12 bytes per line, 14 per stride.
    std::vector<uint8_t> payload = pattern(14 * 2);
    auto cropped = crop(frame_of(payload, pfnc::BayerRG12Packed, 8, 2, 2), {4, 1, 4, 1});
    ASSERT_TRUE(cropped);
    EXPECT_EQ(cropped->buffer.data(), payload.data() + 6);
    EXPECT_EQ(cropped->width, 4u);
    EXPECT_EQ(cropped->height, 2u);
    EXPECT_EQ(cropped->padding_x, 8);
}
