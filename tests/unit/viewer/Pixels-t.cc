#include <gtest/gtest.h>

#include <vector>

#include "Pixels.h"

using namespace kickcam;
using namespace kickcam::viewer;

namespace
{
    constexpr uint32_t MONO8 = 0x01080001;
    constexpr uint32_t BAYER_BG8 = 0x0108000B;
    constexpr uint32_t BAYER_BG12 = 0x01100013;
    constexpr uint32_t BAYER_BG12_PACKED = 0x010C002D;

    Frame frame_of(std::vector<uint8_t>& payload, uint32_t pixel_format, uint32_t width, uint32_t height, uint16_t padding_x = 0)
    {
        Frame frame{};
        frame.buffer = payload;
        frame.size = payload.size();
        frame.status = FrameStatus::complete;
        frame.pixel_format = pixel_format;
        frame.width = width;
        frame.height = height;
        frame.padding_x = padding_x;
        return frame;
    }

    // Lines of samples, encoded as the pixel format's depth.
    std::vector<uint8_t> encode(std::vector<uint16_t> const& samples, std::size_t width, Depth depth)
    {
        std::vector<uint8_t> payload;
        for (std::size_t i = 0; i < samples.size(); ++i)
        {
            uint16_t const sample = samples[i];
            if (depth == Depth::bits8)
            {
                payload.push_back(static_cast<uint8_t>(sample));
            }
            else if (depth != Depth::packed12)
            {
                payload.push_back(static_cast<uint8_t>(sample));
                payload.push_back(static_cast<uint8_t>(sample >> 8));
            }
            else if (i % width % 2 == 0)
            {
                payload.push_back(static_cast<uint8_t>(sample >> 4));
                payload.push_back(static_cast<uint8_t>(sample & 0xF));
                payload.push_back(0);
            }
            else
            {
                payload[payload.size() - 2] = static_cast<uint8_t>(payload[payload.size() - 2] | (sample & 0xF) << 4);
                payload.back() = static_cast<uint8_t>(sample >> 4);
            }
        }
        return payload;
    }
}

TEST(Pixels, formats)
{
    struct Case
    {
        uint32_t pixel_format;
        Layout layout;
        Depth depth;
        int red_x;
        int red_y;
    };
    for (Case const& c : {Case{0x01080001, Layout::mono, Depth::bits8, 0, 0}, Case{0x02180014, Layout::rgb, Depth::bits8, 0, 0},
                          Case{0x02180015, Layout::bgr, Depth::bits8, 0, 0}, Case{0x01080009, Layout::bayer, Depth::bits8, 0, 0},
                          Case{0x01080008, Layout::bayer, Depth::bits8, 1, 0}, Case{0x0108000A, Layout::bayer, Depth::bits8, 0, 1},
                          Case{0x0108000B, Layout::bayer, Depth::bits8, 1, 1}, Case{0x01100011, Layout::bayer, Depth::bits12, 0, 0},
                          Case{0x01100010, Layout::bayer, Depth::bits12, 1, 0}, Case{0x01100012, Layout::bayer, Depth::bits12, 0, 1},
                          Case{0x01100013, Layout::bayer, Depth::bits12, 1, 1}, Case{0x010C002B, Layout::bayer, Depth::packed12, 0, 0},
                          Case{0x010C002A, Layout::bayer, Depth::packed12, 1, 0}, Case{0x010C002C, Layout::bayer, Depth::packed12, 0, 1},
                          Case{0x010C002D, Layout::bayer, Depth::packed12, 1, 1}, Case{0x01100003, Layout::mono, Depth::bits10, 0, 0},
                          Case{0x01100005, Layout::mono, Depth::bits12, 0, 0}, Case{0x01100007, Layout::mono, Depth::bits16, 0, 0},
                          Case{0x0110000D, Layout::bayer, Depth::bits10, 0, 0}, Case{0x0110000C, Layout::bayer, Depth::bits10, 1, 0},
                          Case{0x0110000E, Layout::bayer, Depth::bits10, 0, 1}, Case{0x0110000F, Layout::bayer, Depth::bits10, 1, 1},
                          Case{0x0110002F, Layout::bayer, Depth::bits16, 0, 0}, Case{0x0110002E, Layout::bayer, Depth::bits16, 1, 0},
                          Case{0x01100030, Layout::bayer, Depth::bits16, 0, 1}, Case{0x01100031, Layout::bayer, Depth::bits16, 1, 1}})
    {
        auto format = format_of(c.pixel_format);
        ASSERT_TRUE(format) << std::hex << c.pixel_format;
        EXPECT_EQ(format->layout, c.layout);
        EXPECT_EQ(format->depth, c.depth);
        EXPECT_EQ(format->red_x, c.red_x);
        EXPECT_EQ(format->red_y, c.red_y);
    }
    EXPECT_EQ(format_of(0x02100032).error(), Errc::not_implemented); // YUV422_8
}

TEST(Pixels, line_bytes)
{
    EXPECT_EQ(line_bytes(*format_of(MONO8), 5), 5u);
    EXPECT_EQ(line_bytes(*format_of(0x02180014), 5), 15u);
    EXPECT_EQ(line_bytes(*format_of(BAYER_BG12), 5), 10u);
    EXPECT_EQ(line_bytes(*format_of(BAYER_BG12_PACKED), 4), 6u);
    EXPECT_EQ(line_bytes(*format_of(BAYER_BG12_PACKED), 5), 8u);
    EXPECT_EQ(line_bytes(*format_of(0x01100003), 5), 10u); // Mono10
    EXPECT_EQ(line_bytes(*format_of(0x01100031), 5), 10u); // BayerBG16
}

TEST(Pixels, image_format_needs_the_whole_image)
{
    std::vector<uint8_t> payload(5);
    EXPECT_TRUE(image_format(frame_of(payload, MONO8, 2, 2, 1)));
    EXPECT_EQ(image_format(frame_of(payload, MONO8, 2, 3, 1)).error(), Errc::out_of_range);
    EXPECT_EQ(image_format(frame_of(payload, MONO8, 0, 0)).error(), Errc::out_of_range);
    EXPECT_EQ(image_format(frame_of(payload, 0x02100032, 1, 1)).error(), Errc::not_implemented);
    std::vector<uint8_t> packed(6);
    EXPECT_TRUE(image_format(frame_of(packed, BAYER_BG12_PACKED, 2, 2)));
    EXPECT_EQ(image_format(frame_of(packed, BAYER_BG12_PACKED, 4, 2)).error(), Errc::out_of_range);
}

TEST(Pixels, unpack12_takes_two_pixels_from_three_bytes)
{
    // Width 3: a pair, then a lone pixel, then one byte of padding.
    std::vector<uint8_t> payload{0xAB, 0xDC, 0xEF, 0x12, 0x03, 0xEE,
                                 0x45, 0x76, 0x89, 0xFF, 0x0A, 0xEE};
    std::vector<uint16_t> samples;
    unpack12(frame_of(payload, BAYER_BG12_PACKED, 3, 2, 1), samples);
    EXPECT_EQ(samples, (std::vector<uint16_t>{0xABC, 0xEFD, 0x123, 0x456, 0x897, 0xFFA}));
}

TEST(Pixels, encode_matches_unpack12)
{
    std::vector<uint16_t> const samples{0x123, 0xFED, 0x000, 0xA5A};
    std::vector<uint8_t> payload = encode(samples, 4, Depth::packed12);
    std::vector<uint16_t> unpacked;
    unpack12(frame_of(payload, BAYER_BG12_PACKED, 4, 1), unpacked);
    EXPECT_EQ(unpacked, samples);
}

TEST(Pixels, mean_level_is_a_fraction_of_full_scale)
{
    struct Case
    {
        uint32_t pixel_format;
        Depth depth;
        uint16_t sample;
    };
    for (Case const& c : {Case{BAYER_BG8, Depth::bits8, 51}, Case{BAYER_BG12, Depth::bits12, 819},
                          Case{BAYER_BG12_PACKED, Depth::packed12, 819}, Case{0x0110000F, Depth::bits10, 205},
                          Case{0x01100031, Depth::bits16, 13107}, Case{0x01100005, Depth::bits12, 819}})
    {
        std::vector<uint8_t> payload = encode(std::vector<uint16_t>(16 * 16, c.sample), 16, c.depth);
        auto level = mean_level(frame_of(payload, c.pixel_format, 16, 16));
        ASSERT_TRUE(level);
        EXPECT_NEAR(*level, 0.2, 1e-3);
    }
    std::vector<uint8_t> rgb{0, 0, 255};
    EXPECT_NEAR(*mean_level(frame_of(rgb, 0x02180014, 1, 1)), 0.0, 1e-9);
    std::vector<uint8_t> short_payload(3);
    EXPECT_EQ(mean_level(frame_of(short_payload, MONO8, 2, 2)).error(), Errc::out_of_range);
    EXPECT_EQ(mean_level(frame_of(short_payload, 0x02100032, 1, 1)).error(), Errc::not_implemented);
}

TEST(Pixels, channel_means_of_every_bayer_depth)
{
    struct Case
    {
        uint32_t pixel_format;
        Depth depth;
        double full_scale;
    };
    for (Case const& c : {Case{BAYER_BG8, Depth::bits8, 255.0}, Case{BAYER_BG12, Depth::bits12, 4095.0},
                          Case{BAYER_BG12_PACKED, Depth::packed12, 4095.0}})
    {
        // B G / G R cells, 16x2 pixels: two cells sampled.
        std::vector<uint16_t> samples(32);
        for (std::size_t x = 0; x < 16; x += 2)
        {
            samples[x] = 30;
            samples[x + 1] = 60;
            samples[16 + x] = 80;
            samples[16 + x + 1] = 120;
        }
        std::vector<uint8_t> payload = encode(samples, 16, c.depth);
        auto means = channel_means(frame_of(payload, c.pixel_format, 16, 2), {0, 0, 16, 2});
        ASSERT_TRUE(means);
        EXPECT_DOUBLE_EQ((*means)[0], 120.0 / c.full_scale);
        EXPECT_DOUBLE_EQ((*means)[1], 70.0 / c.full_scale);
        EXPECT_DOUBLE_EQ((*means)[2], 30.0 / c.full_scale);
    }
    std::vector<uint8_t> payload(32);
    EXPECT_EQ(channel_means(frame_of(payload, MONO8, 16, 2), {0, 0, 16, 2}).error(), Errc::not_implemented);
    EXPECT_EQ(channel_means(frame_of(payload, BAYER_BG8, 16, 1), {0, 0, 16, 1}).error(), Errc::out_of_range);
    EXPECT_EQ(channel_means(frame_of(payload, BAYER_BG8, 1, 2), {0, 0, 1, 2}).error(), Errc::out_of_range);
}

TEST(Pixels, channel_means_follow_the_pattern)
{
    // The cell holds 1 2 / 3 4: red and blue sit at the pattern's positions.
    struct Case
    {
        uint32_t pixel_format;
        double red;
        double blue;
    };
    for (Case const& c : {Case{0x01080009, 1, 4}, Case{0x01080008, 2, 3}, Case{0x0108000A, 3, 2}, Case{0x0108000B, 4, 1}})
    {
        std::vector<uint8_t> payload{1, 2, 3, 4};
        auto means = channel_means(frame_of(payload, c.pixel_format, 2, 2), {0, 0, 2, 2});
        ASSERT_TRUE(means);
        EXPECT_DOUBLE_EQ((*means)[0] * 255.0, c.red);
        EXPECT_DOUBLE_EQ((*means)[1] * 255.0, (10.0 - c.red - c.blue) / 2.0);
        EXPECT_DOUBLE_EQ((*means)[2] * 255.0, c.blue);
    }
}

TEST(Pixels, spaces_entry_names)
{
    EXPECT_EQ(spaced("BayerRG12Packed"), "Bayer RG 12 Packed");
    EXPECT_EQ(spaced("BayerGB8"), "Bayer GB 8");
    EXPECT_EQ(spaced("RGB8"), "RGB 8");
    EXPECT_EQ(spaced("Mono8"), "Mono 8");
    EXPECT_EQ(spaced("Continuous"), "Continuous");
}

TEST(Pixels, image_format_refuses_dimensions_larger_than_any_payload)
{
    // (height - 1) * (line + padding) + line is exactly 2^64 here: it wraps to 0.
    std::vector<uint8_t> payload(16);
    EXPECT_EQ(image_format(frame_of(payload, 0x01100007, 4294836224, 2147549185, 4)).error(), Errc::out_of_range); // Mono16
}

TEST(Pixels, channel_means_of_a_region)
{
    // BayerBG8, 8x2: B G / G R cells, the left four pixels dark, the right four bright.
    std::vector<uint8_t> payload{10, 20, 10, 20, 100, 200, 100, 200,
                                 20, 30, 20, 30, 200, 250, 200, 250};
    Frame const frame = frame_of(payload, BAYER_BG8, 8, 2);

    auto right = channel_means(frame, {4, 0, 4, 2});
    ASSERT_TRUE(right);
    EXPECT_DOUBLE_EQ((*right)[0] * 255.0, 250.0);
    EXPECT_DOUBLE_EQ((*right)[1] * 255.0, 200.0);
    EXPECT_DOUBLE_EQ((*right)[2] * 255.0, 100.0);

    // An odd start snaps to the cell that holds it; the region is clipped to the image.
    auto left = channel_means(frame, {1, 1, 2, 9});
    ASSERT_TRUE(left);
    EXPECT_DOUBLE_EQ((*left)[0] * 255.0, 30.0);

    EXPECT_EQ(channel_means(frame, {8, 0, 4, 2}).error(), Errc::out_of_range);
}
