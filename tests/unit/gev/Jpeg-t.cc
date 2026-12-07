#include <gtest/gtest.h>

#include <vector>

#include "kickcam/Error.h"
#include "gev/Jpeg.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::gev;

namespace
{
    std::vector<uint8_t> concat(std::initializer_list<std::vector<uint8_t>> parts)
    {
        std::vector<uint8_t> all;
        for (auto const& part : parts)
        {
            all.insert(all.end(), part.begin(), part.end());
        }
        return all;
    }

    std::vector<uint8_t> const SOI{0xFF, 0xD8};
    std::vector<uint8_t> const EOI{0xFF, 0xD9};
    std::vector<uint8_t> const DHT{0xFF, 0xC4, 0x00, 0x04, 0x00, 0x00};
    std::vector<uint8_t> const SOS{0xFF, 0xDA, 0x00, 0x08, 0x01, 0x01, 0x00, 0x00, 0x3F, 0x00};
    std::vector<uint8_t> const DATA{0x12, 0xFF, 0x00, 0x34, 0xFF, 0xD0, 0x56, 0xFF, 0xFF, 0xD7, 0x78};

    // A frame header of 640 x 480, one component.
    std::vector<uint8_t> frame_header(uint8_t marker)
    {
        return {0xFF, marker, 0x00, 0x0B, 0x08, 0x01, 0xE0, 0x02, 0x80, 0x01, 0x01, 0x11, 0x00};
    }
}

TEST(JpegParse, ReadsTheFrameHeaderOfABaselineStream)
{
    auto const data = jpeg_stream(1600, 1200, 3, 100);
    for (auto scan : {jpeg::Scan::headers, jpeg::Scan::to_eoi})
    {
        auto image = jpeg::parse(data, scan);
        ASSERT_TRUE(image) << image.error().message();
        EXPECT_EQ(image->width, 1600u);
        EXPECT_EQ(image->height, 1200u);
        EXPECT_EQ(image->components, 3);
        EXPECT_EQ(image->size, data.size());
    }
    auto grey = jpeg::parse(jpeg_stream(8, 8, 1, 10), jpeg::Scan::headers);
    ASSERT_TRUE(grey);
    EXPECT_EQ(grey->components, 1);
}

TEST(JpegParse, WalksTheScansOfAProgressiveStream)
{
    auto const data = concat({SOI, DHT, frame_header(0xC2), SOS, DATA, DHT, SOS, DATA, EOI});
    auto image = jpeg::parse(data, jpeg::Scan::to_eoi);
    ASSERT_TRUE(image) << image.error().message();
    EXPECT_EQ(image->width, 640u);
    EXPECT_EQ(image->height, 480u);
    EXPECT_EQ(image->components, 1);
    EXPECT_EQ(image->size, data.size());
}

TEST(JpegParse, SkipsAThumbnailBeforeTheFrameHeader)
{
    std::vector<uint8_t> const thumbnail{0xFF, 0xE1, 0x00, 0x0A, 0xFF, 0xD8, 0xFF, 0xC0, 0x00, 0x00, 0xFF, 0xD9};
    auto const data = concat({SOI, thumbnail, frame_header(0xC0), SOS, DATA, EOI});
    for (auto scan : {jpeg::Scan::headers, jpeg::Scan::to_eoi})
    {
        auto image = jpeg::parse(data, scan);
        ASSERT_TRUE(image) << image.error().message();
        EXPECT_EQ(image->width, 640u);
        EXPECT_EQ(image->size, data.size());
    }
}

TEST(JpegParse, EndsAtEoiBeforeThePadding)
{
    auto const data = concat({SOI, frame_header(0xC1), SOS, DATA, EOI});
    auto const padded = concat({data, std::vector<uint8_t>(50, 0x00), EOI});
    auto image = jpeg::parse(padded, jpeg::Scan::to_eoi);
    ASSERT_TRUE(image) << image.error().message();
    EXPECT_EQ(image->size, data.size());
}

TEST(JpegParse, FailsWithoutStartFrameHeaderOrEnd)
{
    auto const data = concat({SOI, frame_header(0xC0), SOS, DATA, EOI});
    EXPECT_EQ(error_of(jpeg::parse(std::span{data}.subspan(2), jpeg::Scan::headers)), Errc::protocol_error);
    EXPECT_EQ(error_of(jpeg::parse(concat({SOI, SOS, DATA, EOI}), jpeg::Scan::to_eoi)), Errc::protocol_error);
    EXPECT_EQ(error_of(jpeg::parse(concat({SOI, DHT, EOI}), jpeg::Scan::to_eoi)), Errc::protocol_error);
    EXPECT_EQ(error_of(jpeg::parse(concat({SOI, DHT, SOS}), jpeg::Scan::headers)), Errc::protocol_error);

    // Cut in the coded data: the frame header is there, the end is not.
    auto const cut = std::span{data}.first(data.size() - 3);
    EXPECT_TRUE(jpeg::parse(cut, jpeg::Scan::headers));
    EXPECT_EQ(error_of(jpeg::parse(cut, jpeg::Scan::to_eoi)), Errc::protocol_error);
}

TEST(JpegParse, FailsOnASegmentCutShort)
{
    auto header = frame_header(0xC0);
    EXPECT_EQ(error_of(jpeg::parse(concat({SOI, header}), jpeg::Scan::to_eoi)), Errc::protocol_error);
    EXPECT_EQ(error_of(jpeg::parse(concat({SOI, std::vector<uint8_t>(header.begin(), header.end() - 1)}), jpeg::Scan::headers)),
              Errc::protocol_error);
    EXPECT_EQ(error_of(jpeg::parse(concat({SOI, {0xFF, 0xE0, 0x00, 0x01}, header}), jpeg::Scan::headers)), Errc::protocol_error);
    EXPECT_EQ(error_of(jpeg::parse(concat({SOI, {0xFF, 0xC0, 0x00, 0x05, 0x08, 0x00, 0x10}}), jpeg::Scan::headers)),
              Errc::protocol_error);
    EXPECT_EQ(error_of(jpeg::parse(concat({SOI, {0xFF}}), jpeg::Scan::headers)), Errc::protocol_error);

    header[6] = 0x00; // height 0, defined by a DNL segment
    header[5] = 0x00;
    EXPECT_EQ(error_of(jpeg::parse(concat({SOI, header}), jpeg::Scan::headers)), Errc::protocol_error);
}
