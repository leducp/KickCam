#include <gtest/gtest.h>

#include <turbojpeg.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <vector>

#include "kickcam/PixelFormat.h"
#include "kickcam/processing/Converter.h"
#include "kickcam/processing/Demosaic.h"
#include "kickcam/processing/Selector.h"
#include "gev/Jpeg.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::processing;

namespace
{
    constexpr uint32_t WIDTH = 32;
    constexpr uint32_t HEIGHT = 16;

    std::vector<uint8_t> gradient(uint32_t width = WIDTH, uint32_t height = HEIGHT)
    {
        std::vector<uint8_t> rgb;
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                rgb.push_back(static_cast<uint8_t>(x * 8));
                rgb.push_back(static_cast<uint8_t>(y * 16));
                rgb.push_back(128);
            }
        }
        return rgb;
    }

    std::vector<uint8_t> compress(std::vector<uint8_t> const& rgb, int subsampling = TJSAMP_422, uint32_t width = WIDTH,
                                  uint32_t height = HEIGHT, int restart_rows = 0, bool progressive = false)
    {
        tjhandle handle = tj3Init(TJINIT_COMPRESS);
        tj3Set(handle, TJPARAM_QUALITY, 95);
        tj3Set(handle, TJPARAM_SUBSAMP, subsampling);
        tj3Set(handle, TJPARAM_RESTARTROWS, restart_rows);
        tj3Set(handle, TJPARAM_PROGRESSIVE, static_cast<int>(progressive));
        unsigned char* data = nullptr;
        std::size_t size = 0;
        int pixel_format = TJPF_RGB;
        if (subsampling == TJSAMP_GRAY)
        {
            pixel_format = TJPF_GRAY;
        }
        int const compressed = tj3Compress8(handle, rgb.data(), static_cast<int>(width), 0, static_cast<int>(height), pixel_format,
                                            &data, &size);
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

    result<std::vector<uint8_t>> decode(Demosaic& demosaic, std::vector<uint8_t>& jpeg, Settings const& settings = {},
                                        uint32_t width = WIDTH, uint32_t height = HEIGHT)
    {
        auto bytes = image_bytes(settings.pixel_format, width, height);
        if (not bytes)
        {
            return std::unexpected(bytes.error());
        }
        std::vector<uint8_t> out(*bytes);
        if (auto converted = demosaic.convert(frame_of(jpeg, pfnc::JPEG, width, height), settings, out); not converted)
        {
            return std::unexpected(converted.error());
        }
        return out;
    }

    void expect_close(std::vector<uint8_t> const& decoded, std::vector<uint8_t> const& original, int tolerance = 12)
    {
        ASSERT_EQ(decoded.size(), original.size());
        for (std::size_t i = 0; i < decoded.size(); ++i)
        {
            ASSERT_LE(std::abs(decoded[i] - original[i]), tolerance) << "byte " << i;
        }
    }
}

TEST(Jpeg, decodes_into_rgb_and_bgr)
{
    std::vector<uint8_t> const original = gradient();
    std::vector<uint8_t> jpeg = compress(original);
    Demosaic demosaic{0};
    auto rgb = decode(demosaic, jpeg);
    ASSERT_TRUE(rgb);
    expect_close(*rgb, original);

    Settings settings;
    settings.pixel_format = pfnc::BGR8;
    auto bgr = decode(demosaic, jpeg, settings);
    ASSERT_TRUE(bgr);
    for (std::size_t i = 0; i < bgr->size(); i += 3)
    {
        ASSERT_EQ((*bgr)[i], (*rgb)[i + 2]);
        ASSERT_EQ((*bgr)[i + 2], (*rgb)[i]);
    }
}

TEST(Jpeg, fast_quality_takes_libjpeg_turbos_fast_idct)
{
    std::vector<uint8_t> jpeg = compress(gradient());
    std::vector<std::vector<uint8_t>> decoded;
    for (Quality quality : {Quality::proper, Quality::fast})
    {
        tjhandle handle = tj3Init(TJINIT_DECOMPRESS);
        tj3Set(handle, TJPARAM_FASTDCT, static_cast<int>(quality == Quality::fast));
        std::vector<uint8_t> expected(std::size_t{WIDTH} * HEIGHT * 3);
        ASSERT_EQ(tj3Decompress8(handle, jpeg.data(), jpeg.size(), expected.data(), 0, TJPF_RGB), 0) << tj3GetErrorStr(handle);
        tj3Destroy(handle);

        Demosaic demosaic{0};
        Settings settings;
        settings.quality = quality;
        auto rgb = decode(demosaic, jpeg, settings);
        ASSERT_TRUE(rgb);
        EXPECT_EQ(*rgb, expected);
        decoded.push_back(*rgb);
    }
    EXPECT_NE(decoded[0], decoded[1]); // the two IDCTs differ on this image, so the test tells them apart
}

TEST(Jpeg, decodes_without_huffman_tables)
{
    std::vector<uint8_t> jpeg = compress(gradient());
    std::vector<uint8_t> stripped = without_huffman_tables(jpeg);
    ASSERT_LT(stripped.size(), jpeg.size());

    Demosaic demosaic{0};
    auto with_tables = decode(demosaic, jpeg);
    ASSERT_TRUE(with_tables);
    auto rgb = decode(demosaic, stripped);
    ASSERT_TRUE(rgb) << rgb.error().message();
    EXPECT_EQ(*rgb, *with_tables);
}

TEST(Jpeg, refuses_another_size_or_garbage)
{
    std::vector<uint8_t> jpeg = compress(gradient());
    Demosaic demosaic{0};
    EXPECT_EQ(error_of(decode(demosaic, jpeg, {}, WIDTH * 2, HEIGHT)), Errc::out_of_range);
    std::vector<uint8_t> garbage(64, 0x55);
    EXPECT_EQ(error_of(decode(demosaic, garbage)), Errc::protocol_error);
    EXPECT_TRUE(decode(demosaic, jpeg));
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

    Demosaic demosaic{0};
    EXPECT_FALSE(decode(demosaic, cut));
    for (int i = 0; i < 2; ++i)
    {
        auto decoded = decode(demosaic, jpeg);
        EXPECT_TRUE(decoded) << decoded.error().message();
    }
}

TEST(Jpeg, decodes_into_ycbcr_of_every_subsampling)
{
    std::vector<uint8_t> const original = gradient();
    std::vector<uint8_t> grey;
    for (std::size_t i = 0; i < original.size(); i += 3)
    {
        grey.push_back(original[i]);
    }
    std::vector<uint8_t> grey_rgb;
    for (uint8_t sample : grey)
    {
        grey_rgb.insert(grey_rgb.end(), {sample, sample, sample});
    }
    Demosaic demosaic{WIDTH};
    for (int subsampling : {TJSAMP_444, TJSAMP_422, TJSAMP_420, TJSAMP_GRAY})
    {
        std::vector<uint8_t> source = original;
        std::vector<uint8_t> jpeg = compress(original, subsampling);
        if (subsampling == TJSAMP_GRAY)
        {
            source = grey_rgb;
            jpeg = compress(grey, subsampling);
        }
        for (uint32_t output : YCBCR)
        {
            Settings settings;
            settings.pixel_format = output;
            std::vector<uint8_t> encoded(*image_bytes(output, WIDTH, HEIGHT));
            ASSERT_TRUE(demosaic.convert(frame_of(source, pfnc::RGB8, WIDTH, HEIGHT), settings, encoded));
            auto decoded = decode(demosaic, jpeg, settings);
            ASSERT_TRUE(decoded) << decoded.error().message();
            SCOPED_TRACE(testing::Message() << "subsampling " << subsampling << " to " << std::hex << output);
            expect_close(*decoded, encoded, 8);
        }
    }
}

TEST(Jpeg, jfif_420_copies_its_planes_into_nv12)
{
    std::vector<uint8_t> jpeg = compress(gradient(), TJSAMP_420);
    tjhandle handle = tj3Init(TJINIT_DECOMPRESS);
    std::vector<uint8_t> planes(WIDTH * HEIGHT * 3 / 2);
    std::array<unsigned char*, 3> starts{planes.data(), planes.data() + WIDTH * HEIGHT, planes.data() + WIDTH * HEIGHT * 5 / 4};
    ASSERT_EQ(tj3DecompressToYUVPlanes8(handle, jpeg.data(), jpeg.size(), starts.data(), nullptr), 0);
    tj3Destroy(handle);
    std::vector<uint8_t> expected(planes.begin(), planes.begin() + WIDTH * HEIGHT);
    for (std::size_t i = 0; i < WIDTH * HEIGHT / 4; ++i)
    {
        expected.insert(expected.end(), {starts[1][i], starts[2][i]});
    }

    Demosaic demosaic{WIDTH};
    Settings settings;
    settings.pixel_format = pfnc::YCbCr420_8_YY_CbCr_Semiplanar;
    auto decoded = decode(demosaic, jpeg, settings);
    ASSERT_TRUE(decoded);
    EXPECT_EQ(*decoded, expected);
}

TEST(Jpeg, reverse_flips_the_image)
{
    std::vector<uint8_t> jpeg = compress(gradient(), TJSAMP_420);
    Demosaic demosaic{WIDTH};
    for (uint32_t output : {pfnc::RGB8, pfnc::YCbCr709_420_8_YY_CbCr_Semiplanar})
    {
        Settings settings;
        settings.pixel_format = output;
        std::vector<uint8_t> const upright = *decode(demosaic, jpeg, settings);
        settings.reverse_x = true;
        std::vector<uint8_t> const mirrored = *decode(demosaic, jpeg, settings);
        settings.reverse_x = false;
        settings.reverse_y = true;
        std::vector<uint8_t> const flipped = *decode(demosaic, jpeg, settings);
        std::size_t unit = 3;
        if (output != pfnc::RGB8)
        {
            unit = 1;
        }
        for (std::size_t y = 0; y < HEIGHT; ++y)
        {
            for (std::size_t x = 0; x < WIDTH; ++x)
            {
                for (std::size_t k = 0; k < unit; ++k)
                {
                    ASSERT_EQ(mirrored[(y * WIDTH + x) * unit + k], upright[(y * WIDTH + WIDTH - 1 - x) * unit + k]);
                    ASSERT_EQ(flipped[(y * WIDTH + x) * unit + k], upright[((HEIGHT - 1 - y) * WIDTH + x) * unit + k]);
                }
            }
        }
        if (output != pfnc::RGB8)
        {
            std::size_t const chroma = WIDTH * HEIGHT;
            for (std::size_t y = 0; y < HEIGHT / 2; ++y)
            {
                for (std::size_t x = 0; x < WIDTH; x += 2)
                {
                    ASSERT_EQ(mirrored[chroma + y * WIDTH + x], upright[chroma + y * WIDTH + WIDTH - 2 - x]);
                    ASSERT_EQ(flipped[chroma + y * WIDTH + x + 1], upright[chroma + (HEIGHT / 2 - 1 - y) * WIDTH + x + 1]);
                }
            }
        }
    }
}

TEST(Jpeg, odd_sizes_decode_to_rgb_only)
{
    std::vector<uint8_t> const original = gradient(15, 9);
    std::vector<uint8_t> jpeg = compress(original, TJSAMP_420, 15, 9);
    Demosaic demosaic{16};
    auto rgb = decode(demosaic, jpeg, {}, 15, 9);
    ASSERT_TRUE(rgb);
    expect_close(*rgb, original);
    Settings settings;
    settings.pixel_format = pfnc::YCbCr422_8;
    std::vector<uint8_t> out(15 * 9 * 3);
    EXPECT_EQ(error_of(demosaic.convert(frame_of(jpeg, pfnc::JPEG, 15, 9), settings, out)), Errc::out_of_range);
}

TEST(Jpeg, gvsp_receivers_find_the_geometry_and_end_libjpeg_turbo_writes)
{
    for (int subsampling : {TJSAMP_422, TJSAMP_420, TJSAMP_444, TJSAMP_GRAY})
    {
        for (int restart_rows : {0, 1})
        {
            std::vector<uint8_t> jpeg = compress(gradient(64, 48), subsampling, 64, 48, restart_rows);
            std::size_t const size = jpeg.size();
            jpeg.resize(size + 100, 0x00);
            auto image = gev::jpeg::parse(jpeg, gev::jpeg::Scan::to_eoi);
            ASSERT_TRUE(image) << image.error().message();
            EXPECT_EQ(image->width, 64u);
            EXPECT_EQ(image->height, 48u);
            uint8_t components = 3;
            if (subsampling == TJSAMP_GRAY)
            {
                components = 1;
            }
            EXPECT_EQ(image->components, components);
            EXPECT_EQ(image->size, size);
        }
    }
}

TEST(Jpeg, refuses_more_than_100_progressive_scans)
{
    std::vector<uint8_t> const original = gradient();
    std::vector<uint8_t> jpeg = compress(original, TJSAMP_422, WIDTH, HEIGHT, 0, true);
    Settings ycbcr;
    ycbcr.pixel_format = pfnc::YCbCr422_8;
    Demosaic demosaic{WIDTH};
    auto rgb = decode(demosaic, jpeg);
    ASSERT_TRUE(rgb);
    expect_close(*rgb, original);
    ASSERT_TRUE(decode(demosaic, jpeg, ycbcr));

    // Entropy-coded data holds no FF DA. libjpeg-turbo only warns about a repeated scan.
    std::size_t last = 0;
    for (std::size_t i = 0; i + 1 < jpeg.size(); ++i)
    {
        if (jpeg[i] == 0xFF and jpeg[i + 1] == 0xDA)
        {
            last = i;
        }
    }
    std::vector<uint8_t> const scan(jpeg.begin() + static_cast<std::ptrdiff_t>(last), jpeg.end() - 2);
    for (int i = 0; i < 100; ++i)
    {
        jpeg.insert(jpeg.end() - 2, scan.begin(), scan.end());
    }
    EXPECT_EQ(error_of(decode(demosaic, jpeg)), Errc::protocol_error);
    EXPECT_EQ(error_of(decode(demosaic, jpeg, ycbcr)), Errc::protocol_error);
}

TEST(Jpeg, selector_reads_the_header_before_growing)
{
    std::vector<uint8_t> jpeg = compress(gradient());
    auto selector = Selector::create(Backend::cpu, WIDTH, HEIGHT);
    ASSERT_TRUE(selector);
    auto image = selector->convert(frame_of(jpeg, pfnc::JPEG, WIDTH, HEIGHT), Settings{});
    ASSERT_TRUE(image);
    uint8_t const* const storage = image->data();

    EXPECT_EQ(error_of(selector->convert(frame_of(jpeg, pfnc::JPEG, 4000, 3000), Settings{})), Errc::out_of_range);
    image = selector->convert(frame_of(jpeg, pfnc::JPEG, WIDTH, HEIGHT), Settings{});
    ASSERT_TRUE(image);
    EXPECT_EQ(image->data(), storage);
}

TEST(Jpeg, selector_copies_422_planes_decoded_by_the_fast_idct)
{
    std::vector<uint8_t> jpeg = compress(gradient(), TJSAMP_422);
    auto selector = Selector::create(Backend::cpu, WIDTH, HEIGHT);
    ASSERT_TRUE(selector);
    std::vector<std::vector<uint8_t>> decoded;
    for (Quality quality : {Quality::proper, Quality::fast})
    {
        tjhandle handle = tj3Init(TJINIT_DECOMPRESS);
        tj3Set(handle, TJPARAM_FASTDCT, static_cast<int>(quality == Quality::fast));
        std::vector<uint8_t> planes(WIDTH * HEIGHT * 2);
        std::array<unsigned char*, 3> starts{planes.data(), planes.data() + WIDTH * HEIGHT, planes.data() + WIDTH * HEIGHT * 3 / 2};
        ASSERT_EQ(tj3DecompressToYUVPlanes8(handle, jpeg.data(), jpeg.size(), starts.data(), nullptr), 0);
        tj3Destroy(handle);
        std::vector<uint8_t> expected;
        for (std::size_t i = 0; i < WIDTH * HEIGHT / 2; ++i)
        {
            expected.insert(expected.end(), {starts[0][2 * i], starts[1][i], starts[0][2 * i + 1], starts[2][i]});
        }

        Settings settings;
        settings.quality = quality;
        settings.pixel_format = pfnc::YCbCr422_8;
        auto image = selector->convert(frame_of(jpeg, pfnc::JPEG, WIDTH, HEIGHT), settings);
        ASSERT_TRUE(image);
        EXPECT_TRUE(std::ranges::equal(*image, expected));
        decoded.push_back(expected);
    }
    EXPECT_NE(decoded[0], decoded[1]);
}
