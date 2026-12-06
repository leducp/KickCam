#include <gtest/gtest.h>

#include <vector>

#include "kickcam/PixelFormat.h"
#include "kickcam/processing/Format.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::processing;

TEST(Format, formats)
{
    struct Case
    {
        uint32_t pixel_format;
        Layout layout;
        Depth depth;
        int red_x;
        int red_y;
    };
    for (Case const& c : {Case{pfnc::Mono8, Layout::mono, Depth::bits8, 0, 0}, Case{pfnc::RGB8, Layout::rgb, Depth::bits8, 0, 0},
                          Case{pfnc::BGR8, Layout::bgr, Depth::bits8, 0, 0}, Case{pfnc::BayerRG8, Layout::bayer, Depth::bits8, 0, 0},
                          Case{pfnc::BayerGR8, Layout::bayer, Depth::bits8, 1, 0}, Case{pfnc::BayerGB8, Layout::bayer, Depth::bits8, 0, 1},
                          Case{pfnc::BayerBG8, Layout::bayer, Depth::bits8, 1, 1}, Case{pfnc::BayerRG12, Layout::bayer, Depth::bits12, 0, 0},
                          Case{pfnc::BayerGR12, Layout::bayer, Depth::bits12, 1, 0}, Case{pfnc::BayerGB12, Layout::bayer, Depth::bits12, 0, 1},
                          Case{pfnc::BayerBG12, Layout::bayer, Depth::bits12, 1, 1}, Case{pfnc::BayerRG12Packed, Layout::bayer, Depth::packed12, 0, 0},
                          Case{pfnc::BayerGR12Packed, Layout::bayer, Depth::packed12, 1, 0}, Case{pfnc::BayerGB12Packed, Layout::bayer, Depth::packed12, 0, 1},
                          Case{pfnc::BayerBG12Packed, Layout::bayer, Depth::packed12, 1, 1}, Case{pfnc::Mono10, Layout::mono, Depth::bits10, 0, 0},
                          Case{pfnc::Mono12, Layout::mono, Depth::bits12, 0, 0}, Case{pfnc::Mono16, Layout::mono, Depth::bits16, 0, 0},
                          Case{pfnc::BayerRG10, Layout::bayer, Depth::bits10, 0, 0}, Case{pfnc::BayerGR10, Layout::bayer, Depth::bits10, 1, 0},
                          Case{pfnc::BayerGB10, Layout::bayer, Depth::bits10, 0, 1}, Case{pfnc::BayerBG10, Layout::bayer, Depth::bits10, 1, 1},
                          Case{pfnc::BayerRG16, Layout::bayer, Depth::bits16, 0, 0}, Case{pfnc::BayerGR16, Layout::bayer, Depth::bits16, 1, 0},
                          Case{pfnc::BayerGB16, Layout::bayer, Depth::bits16, 0, 1}, Case{pfnc::BayerBG16, Layout::bayer, Depth::bits16, 1, 1},
                          Case{pfnc::YUV422_8, Layout::yuyv, Depth::bits8, 0, 0}, Case{pfnc::YUV422_8_UYVY, Layout::uyvy, Depth::bits8, 0, 0},
                          Case{pfnc::Coord3D_C16, Layout::depth, Depth::bits16, 0, 0}, Case{pfnc::JPEG, Layout::jpeg, Depth::bits8, 0, 0}})
    {
        auto format = format_of(c.pixel_format);
        ASSERT_TRUE(format) << std::hex << c.pixel_format;
        EXPECT_EQ(format->layout, c.layout);
        EXPECT_EQ(format->depth, c.depth);
        EXPECT_EQ(format->red_x, c.red_x);
        EXPECT_EQ(format->red_y, c.red_y);
    }
    EXPECT_EQ(format_of(pfnc::YCbCr420_8_YY_CbCr_Semiplanar).error(), Errc::not_implemented);
}

TEST(Format, full_scale)
{
    EXPECT_EQ(full_scale(Depth::bits8), 255u);
    EXPECT_EQ(full_scale(Depth::bits10), 1023u);
    EXPECT_EQ(full_scale(Depth::bits12), 4095u);
    EXPECT_EQ(full_scale(Depth::packed12), 4095u);
    EXPECT_EQ(full_scale(Depth::bits16), 65535u);
}

TEST(Format, line_bytes)
{
    EXPECT_EQ(line_bytes(*format_of(pfnc::Mono8), 5), 5u);
    EXPECT_EQ(line_bytes(*format_of(pfnc::RGB8), 5), 15u);
    EXPECT_EQ(line_bytes(*format_of(pfnc::BayerBG12), 5), 10u);
    EXPECT_EQ(line_bytes(*format_of(pfnc::BayerBG12Packed), 4), 6u);
    EXPECT_EQ(line_bytes(*format_of(pfnc::BayerBG12Packed), 5), 8u);
    EXPECT_EQ(line_bytes(*format_of(pfnc::Mono10), 5), 10u);
    EXPECT_EQ(line_bytes(*format_of(pfnc::BayerBG16), 5), 10u);
    EXPECT_EQ(line_bytes(*format_of(pfnc::YUV422_8), 4), 8u);
    EXPECT_EQ(line_bytes(*format_of(pfnc::YUV422_8_UYVY), 4), 8u);
    EXPECT_EQ(line_bytes(*format_of(pfnc::Coord3D_C16), 5), 10u);
}

TEST(Format, image_format_needs_the_whole_image)
{
    std::vector<uint8_t> payload(5);
    EXPECT_TRUE(image_format(frame_of(payload, pfnc::Mono8, 2, 2, 1)));
    EXPECT_EQ(image_format(frame_of(payload, pfnc::Mono8, 2, 3, 1)).error(), Errc::out_of_range);
    EXPECT_EQ(image_format(frame_of(payload, pfnc::Mono8, 0, 0)).error(), Errc::out_of_range);
    EXPECT_EQ(image_format(frame_of(payload, pfnc::YCbCr420_8_YY_CbCr_Semiplanar, 1, 1)).error(), Errc::not_implemented);
    EXPECT_TRUE(image_format(frame_of(payload, pfnc::YUV422_8, 2, 1, 1)));
    EXPECT_EQ(image_format(frame_of(payload, pfnc::YUV422_8, 2, 2)).error(), Errc::out_of_range);
    std::vector<uint8_t> packed(6);
    EXPECT_TRUE(image_format(frame_of(packed, pfnc::BayerBG12Packed, 2, 2)));
    EXPECT_EQ(image_format(frame_of(packed, pfnc::BayerBG12Packed, 4, 2)).error(), Errc::out_of_range);
}

TEST(Format, image_format_takes_jpeg_of_any_size)
{
    std::vector<uint8_t> payload(5);
    EXPECT_TRUE(image_format(frame_of(payload, pfnc::JPEG, 1920, 1080)));
    std::vector<uint8_t> empty;
    EXPECT_EQ(image_format(frame_of(empty, pfnc::JPEG, 1920, 1080)).error(), Errc::out_of_range);
}

TEST(Format, image_format_refuses_dimensions_larger_than_any_payload)
{
    // (height - 1) * (line + padding) + line is exactly 2^64 here: it wraps to 0.
    std::vector<uint8_t> payload(16);
    EXPECT_EQ(image_format(frame_of(payload, pfnc::Mono16, 4294836224, 2147549185, 4)).error(), Errc::out_of_range);
}

TEST(Format, unpack_takes_two_packed12_pixels_from_three_bytes)
{
    // Three pixels: a pair, then a lone pixel.
    std::vector<uint8_t> const line{0xAB, 0xDC, 0xEF, 0x12, 0x03};
    std::vector<uint16_t> samples(3);
    unpack(Depth::packed12, line.data(), 3, samples.data());
    EXPECT_EQ(samples, (std::vector<uint16_t>{0xABC, 0xEFD, 0x123}));
}

TEST(Format, unpack_widens_bytes_and_reads_little_endian_words)
{
    std::vector<uint8_t> const line{0x01, 0xF2, 0x03, 0x02};
    std::vector<uint16_t> samples(4);
    unpack(Depth::bits8, line.data(), 4, samples.data());
    EXPECT_EQ(samples, (std::vector<uint16_t>{0x01, 0xF2, 0x03, 0x02}));
    struct Case
    {
        Depth depth;
        uint16_t first;
    };
    for (Case const& c : {Case{Depth::bits10, 0x201}, Case{Depth::bits12, 0x201}, Case{Depth::bits16, 0xF201}})
    {
        std::vector<uint16_t> words(2);
        unpack(c.depth, line.data(), 2, words.data());
        EXPECT_EQ(words, (std::vector<uint16_t>{c.first, 0x0203}));
    }
}
