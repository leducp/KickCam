#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "fake/Netpbm.h"

using namespace kickcam;
using namespace kickcam::fake;

namespace
{
    std::vector<uint8_t> bytes_of(std::string const& text)
    {
        return {text.begin(), text.end()};
    }

    std::string detail_of(std::string const& text)
    {
        auto parsed = parse_netpbm(bytes_of(text));
        if (parsed)
        {
            return "parsed";
        }
        EXPECT_EQ(parsed.error(), Errc::invalid_parameter);
        return parsed.error().detail;
    }
}

TEST(Netpbm, parses_an_8_bit_pgm_and_its_comments)
{
    auto image = parse_netpbm(bytes_of("P5\n# pfnc 0x01080009\n3 2 #  linear \n255\n\x01\x02\x03\x04\x05\xFF"));
    ASSERT_TRUE(image) << image.error().detail;
    EXPECT_EQ(image->channels, 1u);
    EXPECT_EQ(image->width, 3u);
    EXPECT_EQ(image->height, 2u);
    EXPECT_EQ(image->maxval, 255u);
    EXPECT_EQ(image->comments, (std::vector<std::string>{"pfnc 0x01080009", "linear"}));
    EXPECT_EQ(image->samples, (std::vector<uint16_t>{1, 2, 3, 4, 5, 255}));
}

TEST(Netpbm, parses_a_16_bit_ppm_big_endian)
{
    std::string text = "P6 1 1 65535\n";
    text += std::string{"\x01\x02\x00\x10\xFF\xFF", 6};
    auto image = parse_netpbm(bytes_of(text));
    ASSERT_TRUE(image) << image.error().detail;
    EXPECT_EQ(image->channels, 3u);
    EXPECT_EQ(image->samples, (std::vector<uint16_t>{0x0102, 0x0010, 0xFFFF}));
}

TEST(Netpbm, names_the_problem)
{
    EXPECT_EQ(detail_of("P3 1 1 255\n1 2 3"), "not a binary PGM (P5) or PPM (P6)");
    EXPECT_EQ(detail_of("P5 x 1 255\n"), "bad width");
    EXPECT_EQ(detail_of("P5 0 1 255\n"), "empty image 0 x 1");
    EXPECT_EQ(detail_of("P5 1 1 70000\n"), "maxval 70000 outside 1 to 65535");
    EXPECT_EQ(detail_of("P5 1 1 255"), "no blank after maxval");
    EXPECT_EQ(detail_of("P5 2 1 255\n\x01"), "1 bytes of raster, 2 x 1 needs 2");
    EXPECT_EQ(detail_of("P5 1 1 100\n\x65"), "sample 101 above maxval 100");
}
