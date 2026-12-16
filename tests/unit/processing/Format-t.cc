#include <gtest/gtest.h>

#include <array>
#include <bit>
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
                          Case{pfnc::Coord3D_C16, Layout::depth, Depth::bits16, 0, 0}, Case{pfnc::JPEG, Layout::jpeg, Depth::bits8, 0, 0},
                          Case{pfnc::Mono10p, Layout::mono, Depth::packed10p, 0, 0}, Case{pfnc::Mono12p, Layout::mono, Depth::packed12p, 0, 0},
                          Case{pfnc::Mono14p, Layout::mono, Depth::packed14p, 0, 0}, Case{pfnc::BayerRG10p, Layout::bayer, Depth::packed10p, 0, 0},
                          Case{pfnc::BayerGR10p, Layout::bayer, Depth::packed10p, 1, 0}, Case{pfnc::BayerGB10p, Layout::bayer, Depth::packed10p, 0, 1},
                          Case{pfnc::BayerBG10p, Layout::bayer, Depth::packed10p, 1, 1}, Case{pfnc::BayerRG12p, Layout::bayer, Depth::packed12p, 0, 0},
                          Case{pfnc::BayerGR12p, Layout::bayer, Depth::packed12p, 1, 0}, Case{pfnc::BayerGB12p, Layout::bayer, Depth::packed12p, 0, 1},
                          Case{pfnc::BayerBG12p, Layout::bayer, Depth::packed12p, 1, 1}, Case{pfnc::YCbCr422_8, Layout::yuyv, Depth::bits8, 0, 0},
                          Case{pfnc::YCbCr601_422_8, Layout::yuyv, Depth::bits8, 0, 0},
                          Case{pfnc::YCbCr601_422_8_CbYCrY, Layout::uyvy, Depth::bits8, 0, 0}})
    {
        auto format = format_of(c.pixel_format);
        ASSERT_TRUE(format) << std::hex << c.pixel_format;
        EXPECT_EQ(format->layout, c.layout);
        EXPECT_EQ(format->depth, c.depth);
        EXPECT_EQ(format->red_x, c.red_x);
        EXPECT_EQ(format->red_y, c.red_y);
        bool const full = c.pixel_format == pfnc::YCbCr422_8 or c.pixel_format == pfnc::YUV422_8 or c.pixel_format == pfnc::YUV422_8_UYVY;
        EXPECT_EQ(format->full_range, full) << std::hex << c.pixel_format;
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
    EXPECT_EQ(full_scale(Depth::packed10p), 1023u);
    EXPECT_EQ(full_scale(Depth::packed12p), 4095u);
    EXPECT_EQ(full_scale(Depth::packed14p), 16383u);
}

TEST(Format, alignment_is_a_packed_group)
{
    EXPECT_EQ(alignment(Depth::bits8), 1u);
    EXPECT_EQ(alignment(Depth::bits12), 1u);
    EXPECT_EQ(alignment(Depth::packed12), 1u);
    EXPECT_EQ(alignment(Depth::packed10p), 4u);
    EXPECT_EQ(alignment(Depth::packed12p), 2u);
    EXPECT_EQ(alignment(Depth::packed14p), 4u);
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
    EXPECT_EQ(line_bytes(*format_of(pfnc::Mono10p), 8), 10u);
    EXPECT_EQ(line_bytes(*format_of(pfnc::BayerRG12p), 6), 9u);
    EXPECT_EQ(line_bytes(*format_of(pfnc::Mono14p), 4), 7u);
    EXPECT_EQ(line_bytes(*format_of(pfnc::YCbCr422_8), 4), 8u);
}

TEST(Format, image_format_needs_packed_lines_of_whole_groups)
{
    std::vector<uint8_t> payload(6);
    EXPECT_TRUE(image_format(frame_of(payload, pfnc::Mono12p, 2, 2)));
    EXPECT_EQ(image_format(frame_of(payload, pfnc::Mono12p, 2, 3)).error(), Errc::out_of_range);
    EXPECT_EQ(image_format(frame_of(payload, pfnc::Mono12p, 3, 1)).error(), Errc::out_of_range);
    EXPECT_TRUE(image_format(frame_of(payload, pfnc::Mono10p, 4, 1, 1)));
    EXPECT_EQ(image_format(frame_of(payload, pfnc::Mono10p, 2, 1)).error(), Errc::out_of_range);
    EXPECT_EQ(image_format(frame_of(payload, pfnc::BayerGB10p, 6, 1)).error(), Errc::out_of_range);
    EXPECT_EQ(image_format(frame_of(payload, pfnc::Mono14p, 4, 1)).error(), Errc::out_of_range);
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

TEST(Format, image_format_refuses_a_size_beyond_the_buffer)
{
    std::vector<uint8_t> payload(16);
    Frame raw = frame_of(payload, pfnc::Mono8, 4, 4);
    raw.buffer = raw.buffer.first(8);
    EXPECT_EQ(image_format(raw).error(), Errc::out_of_range);
    EXPECT_EQ(crop(raw, {0, 2, 4, 2}).error(), Errc::out_of_range);
    Frame jpeg = frame_of(payload, pfnc::JPEG, 4, 4);
    jpeg.buffer = jpeg.buffer.first(8);
    EXPECT_EQ(image_format(jpeg).error(), Errc::out_of_range);
}

TEST(Format, image_format_refuses_dimensions_larger_than_any_payload)
{
    // (height - 1) * (line + padding) + line is exactly 2^64 here: it wraps to 0.
    std::vector<uint8_t> payload(16);
    EXPECT_EQ(image_format(frame_of(payload, pfnc::Mono16, 4294836224, 2147549185, 4)).error(), Errc::out_of_range);
}

TEST(Format, unpack_takes_two_packed12_pixels_from_three_bytes)
{
    std::vector<uint8_t> const line{0xAB, 0xDC, 0xEF, 0x12, 0x03};
    std::vector<uint16_t> samples(3);
    unpack(Depth::packed12, line.data(), 3, samples.data());
    EXPECT_EQ(samples, (std::vector<uint16_t>{0xABC, 0xEFD, 0x123}));
}

TEST(Format, unpack_reads_pfnc_lsb_packed_groups)
{
    struct Case
    {
        Depth depth;
        std::size_t bits;
        std::vector<uint8_t> line;
        std::vector<uint16_t> samples;
    };
    for (Case const& c : {Case{Depth::packed10p, 10, {0xAB, 0x36, 0xF7, 0xBE, 0x04, 0x00, 0xFC, 0x5F, 0x95, 0x2A},
                               {0x2AB, 0x1CD, 0x3EF, 0x012, 0x000, 0x3FF, 0x155, 0x0AA}},
                          Case{Depth::packed12p, 12, {0xBC, 0x3A, 0x12, 0xED, 0x1F, 0x00}, {0xABC, 0x123, 0xFED, 0x001}},
                          Case{Depth::packed14p, 14, {0xBC, 0x2A, 0x8D, 0xA4, 0xC5, 0x06, 0xC0, 0xFF, 0x3F, 0x00, 0xF0, 0xF0, 0x54, 0x55},
                               {0x2ABC, 0x1234, 0x2C5A, 0x3001, 0x3FFF, 0x0000, 0x0F0F, 0x1555}}})
    {
        for (std::size_t count = 1; count <= c.samples.size(); ++count)
        {
            std::vector<uint8_t> const line(c.line.begin(), c.line.begin() + static_cast<std::ptrdiff_t>((count * c.bits + 7) / 8));
            std::vector<uint16_t> samples(count);
            unpack(c.depth, line.data(), count, samples.data());
            EXPECT_EQ(samples, std::vector<uint16_t>(c.samples.begin(), c.samples.begin() + static_cast<std::ptrdiff_t>(count)))
                << c.bits << " bits, " << count << " samples";
        }
    }
}

TEST(Format, unpack_reads_long_packed_lines_to_their_last_byte)
{
    for (Depth depth : {Depth::packed10p, Depth::packed12p, Depth::packed14p})
    {
        std::size_t const bits = static_cast<std::size_t>(std::bit_width(full_scale(depth)));
        for (std::size_t count = 1; count <= 40; ++count)
        {
            std::vector<uint8_t> line((count * bits + 7) / 8);
            for (std::size_t i = 0; i < line.size(); ++i)
            {
                line[i] = static_cast<uint8_t>(i * 151 + 7);
            }
            std::vector<uint16_t> expected(count);
            for (std::size_t k = 0; k < count * bits; ++k)
            {
                int const bit = (line[k / 8] >> (k % 8)) & 1;
                expected[k / bits] = static_cast<uint16_t>(expected[k / bits] | bit << (k % bits));
            }
            std::vector<uint16_t> samples(count);
            unpack(depth, line.data(), count, samples.data());
            EXPECT_EQ(samples, expected) << bits << " bits, " << count << " samples";
        }
    }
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

TEST(Format, crop_views_the_region_from_even_coordinates)
{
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
    EXPECT_EQ(crop(frame, {3, 1, 0, 0}).error(), Errc::out_of_range);
    EXPECT_EQ(crop(frame, {3, 1, 2, 0}).error(), Errc::out_of_range);
    EXPECT_EQ(crop(frame, {3, 4, 2, 2}).error(), Errc::out_of_range);
    std::vector<uint8_t> odd = pattern(5 * 4);
    EXPECT_EQ(crop(frame_of(odd, pfnc::Mono8, 5, 4), {5, 0, 2, 2}).error(), Errc::out_of_range);
    EXPECT_EQ(crop(frame_of(payload, pfnc::YCbCr420_8_YY_CbCr_Semiplanar, 4, 4), {0, 0, 2, 2}).error(), Errc::not_implemented);
    EXPECT_EQ(crop(frame_of(payload, pfnc::JPEG, 4, 4), {0, 0, 2, 2}).error(), Errc::not_implemented);
}

TEST(Format, crop_counts_bytes_as_the_depth_lays_them_out)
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

TEST(Format, crop_keeps_whole_packed_groups)
{
    // Mono10p, 12x2: groups of four pixels in five bytes, 15 bytes per line.
    std::vector<uint8_t> payload = pattern(15 * 2);
    auto cropped = crop(frame_of(payload, pfnc::Mono10p, 12, 2), {6, 0, 5, 2});
    ASSERT_TRUE(cropped);
    EXPECT_EQ(cropped->buffer.data(), payload.data() + 5);
    EXPECT_EQ(cropped->width, 4u);
    EXPECT_EQ(cropped->padding_x, 10);
    EXPECT_EQ(crop(frame_of(payload, pfnc::Mono10p, 12, 2), {9, 0, 2, 2}).error(), Errc::out_of_range);
}

TEST(Format, pack_is_the_inverse_of_unpack)
{
    std::array<uint16_t, 7> const samples{1, 2, 3, 4, 1023, 0, 517};
    for (Depth depth : {Depth::bits8, Depth::bits10, Depth::bits12, Depth::bits16, Depth::packed12, Depth::packed10p,
                        Depth::packed12p, Depth::packed14p})
    {
        for (std::size_t count : {std::size_t{4}, std::size_t{7}})
        {
            std::array<uint16_t, 7> fitting{};
            for (std::size_t i = 0; i < count; ++i)
            {
                fitting[i] = static_cast<uint16_t>(samples[i] & full_scale(depth));
            }
            std::vector<uint8_t> line(line_bytes({Layout::mono, depth, 0, 0}, static_cast<uint32_t>(count)) + 1, 0xA5);
            pack(depth, fitting.data(), count, line.data());
            EXPECT_EQ(line.back(), 0xA5) << "wrote past the line";
            std::array<uint16_t, 7> unpacked{};
            unpack(depth, line.data(), count, unpacked.data());
            EXPECT_EQ(unpacked, fitting);
        }
    }
}

TEST(Format, pack_10p_is_an_lsb_bit_stream)
{
    std::array<uint16_t, 4> const samples{1, 2, 3, 4};
    std::array<uint8_t, 5> line{};
    pack(Depth::packed10p, samples.data(), samples.size(), line.data());
    EXPECT_EQ(line, (std::array<uint8_t, 5>{0x01, 0x08, 0x30, 0x00, 0x01}));
}
