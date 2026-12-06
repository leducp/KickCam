#include <gtest/gtest.h>

#include <turbojpeg.h>

#include <cstdlib>
#include <vector>

#include "Jpeg.h"

using namespace kickcam;
using namespace kickcam::viewer;

namespace
{
    constexpr int WIDTH = 32;
    constexpr int HEIGHT = 16;

    // A smooth RGB gradient, as JPEG keeps it closely.
    std::vector<uint8_t> gradient()
    {
        std::vector<uint8_t> rgb;
        for (int y = 0; y < HEIGHT; ++y)
        {
            for (int x = 0; x < WIDTH; ++x)
            {
                rgb.push_back(static_cast<uint8_t>(x * 8));
                rgb.push_back(static_cast<uint8_t>(y * 16));
                rgb.push_back(128);
            }
        }
        return rgb;
    }

    // 4:2:2 at quality 95, with the standard Huffman tables.
    std::vector<uint8_t> compress(std::vector<uint8_t> const& rgb)
    {
        tjhandle handle = tj3Init(TJINIT_COMPRESS);
        tj3Set(handle, TJPARAM_QUALITY, 95);
        tj3Set(handle, TJPARAM_SUBSAMP, TJSAMP_422);
        unsigned char* data = nullptr;
        std::size_t size = 0;
        int const compressed = tj3Compress8(handle, rgb.data(), WIDTH, 0, HEIGHT, TJPF_RGB, &data, &size);
        EXPECT_EQ(compressed, 0) << tj3GetErrorStr(handle);
        std::vector<uint8_t> jpeg(data, data + size);
        tj3Free(data);
        tj3Destroy(handle);
        return jpeg;
    }

    // Drops the DHT segments, as many MJPEG cameras do.
    std::vector<uint8_t> without_huffman_tables(std::vector<uint8_t> const& jpeg)
    {
        std::vector<uint8_t> stripped(jpeg.begin(), jpeg.begin() + 2);
        std::size_t i = 2;
        while (i + 4 <= jpeg.size() and jpeg[i + 1] != 0xDA)
        {
            std::size_t const length = 2 + (std::size_t{jpeg[i + 2]} << 8 | jpeg[i + 3]);
            if (jpeg[i + 1] != 0xC4)
            {
                stripped.insert(stripped.end(), jpeg.begin() + static_cast<std::ptrdiff_t>(i),
                                jpeg.begin() + static_cast<std::ptrdiff_t>(i + length));
            }
            i += length;
        }
        stripped.insert(stripped.end(), jpeg.begin() + static_cast<std::ptrdiff_t>(i), jpeg.end());
        return stripped;
    }

    Frame frame_of(std::vector<uint8_t>& payload, uint32_t width, uint32_t height)
    {
        Frame frame{};
        frame.buffer = payload;
        frame.size = payload.size();
        frame.width = width;
        frame.height = height;
        return frame;
    }

    void expect_close(std::vector<uint8_t> const& decoded, std::vector<uint8_t> const& original)
    {
        ASSERT_EQ(decoded.size(), original.size());
        for (std::size_t i = 0; i < decoded.size(); ++i)
        {
            ASSERT_LE(std::abs(decoded[i] - original[i]), 12) << "sample " << i;
        }
    }
}

TEST(Jpeg, decodes_into_rgb)
{
    std::vector<uint8_t> const original = gradient();
    std::vector<uint8_t> jpeg = compress(original);
    JpegDecoder decoder;
    std::vector<uint8_t> rgb;
    ASSERT_TRUE(decoder.decode(frame_of(jpeg, WIDTH, HEIGHT), rgb));
    expect_close(rgb, original);
}

TEST(Jpeg, decodes_without_huffman_tables)
{
    std::vector<uint8_t> const original = gradient();
    std::vector<uint8_t> jpeg = compress(original);
    std::vector<uint8_t> stripped = without_huffman_tables(jpeg);
    ASSERT_LT(stripped.size(), jpeg.size());

    JpegDecoder decoder;
    std::vector<uint8_t> with_tables;
    ASSERT_TRUE(decoder.decode(frame_of(jpeg, WIDTH, HEIGHT), with_tables));
    std::vector<uint8_t> rgb;
    auto decoded = decoder.decode(frame_of(stripped, WIDTH, HEIGHT), rgb);
    ASSERT_TRUE(decoded) << decoded.error();
    EXPECT_EQ(rgb, with_tables);
}

TEST(Jpeg, refuses_another_size_or_garbage)
{
    std::vector<uint8_t> jpeg = compress(gradient());
    JpegDecoder decoder;
    std::vector<uint8_t> rgb;
    EXPECT_FALSE(decoder.decode(frame_of(jpeg, WIDTH * 2, HEIGHT), rgb));
    std::vector<uint8_t> garbage(64, 0x55);
    EXPECT_FALSE(decoder.decode(frame_of(garbage, WIDTH, HEIGHT), rgb));
    EXPECT_TRUE(decoder.decode(frame_of(jpeg, WIDTH, HEIGHT), rgb));
}

TEST(Jpeg, recovers_after_a_header_cut_short)
{
    std::vector<uint8_t> jpeg = compress(gradient());
    std::size_t sof = 2;
    while (sof + 1 < jpeg.size() and not (jpeg[sof] == 0xFF and jpeg[sof + 1] == 0xC0))
    {
        ++sof;
    }
    ASSERT_LT(sof + 4, jpeg.size());
    std::vector<uint8_t> cut(jpeg.begin(), jpeg.begin() + static_cast<std::ptrdiff_t>(sof + 4));

    JpegDecoder decoder;
    std::vector<uint8_t> rgb;
    EXPECT_FALSE(decoder.decode(frame_of(cut, WIDTH, HEIGHT), rgb));
    for (int i = 0; i < 2; ++i)
    {
        auto decoded = decoder.decode(frame_of(jpeg, WIDTH, HEIGHT), rgb);
        EXPECT_TRUE(decoded) << decoded.error();
    }
}
