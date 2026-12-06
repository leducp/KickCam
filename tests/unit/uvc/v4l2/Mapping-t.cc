#include <gtest/gtest.h>

#include <linux/videodev2.h>

#include <vector>

#include "kickcam/PixelFormat.h"
#include "uvc/v4l2/Mapping.h"

using namespace kickcam;
using namespace kickcam::uvc;
using namespace kickcam::uvc::v4l2;

TEST(Mapping, ControlsWithAnSfncMeaning)
{
    EXPECT_EQ(meaning_of(V4L2_CID_EXPOSURE_ABSOLUTE, ControlType::integer), Meaning::exposure_time_100us);
    EXPECT_EQ(meaning_of(V4L2_CID_EXPOSURE_AUTO, ControlType::menu), Meaning::exposure_auto);
    EXPECT_EQ(meaning_of(V4L2_CID_GAIN, ControlType::integer), Meaning::gain);
    EXPECT_EQ(meaning_of(V4L2_CID_AUTOGAIN, ControlType::boolean), Meaning::gain_auto);
    EXPECT_EQ(meaning_of(V4L2_CID_AUTO_WHITE_BALANCE, ControlType::boolean), Meaning::white_balance_auto);
    EXPECT_EQ(meaning_of(V4L2_CID_GAMMA, ControlType::integer), Meaning::gamma_x100);
}

TEST(Mapping, OtherControlsHaveNoMeaning)
{
    EXPECT_EQ(meaning_of(V4L2_CID_BRIGHTNESS, ControlType::integer), Meaning::none);
    EXPECT_EQ(meaning_of(V4L2_CID_EXPOSURE, ControlType::integer), Meaning::none);
    EXPECT_EQ(meaning_of(V4L2_CID_FOCUS_AUTO, ControlType::boolean), Meaning::none);
}

TEST(Mapping, AMeaningNeedsItsType)
{
    EXPECT_EQ(meaning_of(V4L2_CID_GAIN, ControlType::integer64), Meaning::none);
    EXPECT_EQ(meaning_of(V4L2_CID_EXPOSURE_AUTO, ControlType::integer), Meaning::none);
    EXPECT_EQ(meaning_of(V4L2_CID_AUTOGAIN, ControlType::menu), Meaning::none);
    EXPECT_EQ(meaning_of(V4L2_CID_EXPOSURE_ABSOLUTE, ControlType::integer_menu), Meaning::none);
}

TEST(Mapping, FourccToPfnc)
{
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_GREY), pfnc::Mono8);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_Y16), pfnc::Mono16);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_SBGGR8), pfnc::BayerBG8);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_SRGGB12), pfnc::BayerRG12);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_RGB24), pfnc::RGB8);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_BGR24), pfnc::BGR8);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_YUYV), pfnc::YUV422_8);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_UYVY), pfnc::YUV422_8_UYVY);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_NV12), pfnc::YCbCr420_8_YY_CbCr_Semiplanar);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_Z16), pfnc::Coord3D_C16);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_MJPEG), pfnc::JPEG);
}

TEST(Mapping, UnknownFourccHasNoPfnc)
{
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_Y8I), 0u);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_Y12I), 0u);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_H264), 0u);
}

namespace
{
    v4l2_pix_format pix(uint32_t fourcc, uint32_t width, uint32_t height, uint32_t bytesperline)
    {
        v4l2_pix_format format{};
        format.pixelformat = fourcc;
        format.width = width;
        format.height = height;
        format.bytesperline = bytesperline;
        return format;
    }

    v4l2_buffer dequeued(uint32_t sequence, uint32_t bytesused, uint32_t flags)
    {
        v4l2_buffer buffer{};
        buffer.sequence = sequence;
        buffer.bytesused = bytesused;
        buffer.flags = flags;
        buffer.timestamp = {12, 345678};
        return buffer;
    }
}

TEST(Mapping, BlockIdIsTheSequencePlusOne)
{
    EXPECT_EQ(block_id_of(0, 0), 1u);
    EXPECT_EQ(block_id_of(0, 5), 6u);
    EXPECT_EQ(block_id_of(6, 6), 7u);
    EXPECT_EQ(block_id_of(7, 9), 10u); // two frames dropped
}

TEST(Mapping, BlockIdWidensAcrossTheWrap)
{
    EXPECT_EQ(block_id_of(0xFFFFFFFF, 0xFFFFFFFF), 0x100000000u);
    EXPECT_EQ(block_id_of(0x100000000, 0), 0x100000001u);
    EXPECT_EQ(block_id_of(0x100000001, 1), 0x100000002u);
    EXPECT_EQ(block_id_of(0x1FFFFFFF0, 0xFFFFFFF0), 0x1FFFFFFF1u);
}

TEST(Mapping, FrameOfARawBuffer)
{
    std::vector<uint8_t> memory(640 * 2 * 480);
    Frame const frame = frame_of(dequeued(41, 614400, V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC), pix(V4L2_PIX_FMT_YUYV, 640, 480, 1280), memory, 41);
    EXPECT_EQ(frame.buffer.data(), memory.data());
    EXPECT_EQ(frame.buffer.size(), memory.size());
    EXPECT_EQ(frame.size, 614400u);
    EXPECT_EQ(frame.status, FrameStatus::complete);
    EXPECT_EQ(frame.block_id, 42u);
    EXPECT_EQ(frame.pixel_format, pfnc::YUV422_8);
    EXPECT_EQ(frame.width, 640u);
    EXPECT_EQ(frame.height, 480u);
    EXPECT_EQ(frame.offset_x, 0u);
    EXPECT_EQ(frame.offset_y, 0u);
    EXPECT_EQ(frame.padding_x, 0u);
    EXPECT_EQ(frame.padding_y, 0u);
    EXPECT_EQ(frame.device_timestamp, 12s + 345678us);
}

TEST(Mapping, FramePaddingComesFromTheLineLength)
{
    std::vector<uint8_t> memory(1);
    EXPECT_EQ(frame_of(dequeued(0, 1, 0), pix(V4L2_PIX_FMT_GREY, 422, 240, 448), memory, 0).padding_x, 26u);
    EXPECT_EQ(frame_of(dequeued(0, 1, 0), pix(V4L2_PIX_FMT_Z16, 848, 480, 1696), memory, 0).padding_x, 0u);
    EXPECT_EQ(frame_of(dequeued(0, 1, 0), pix(V4L2_PIX_FMT_MJPEG, 1280, 720, 0), memory, 0).padding_x, 0u);
    EXPECT_EQ(frame_of(dequeued(0, 1, 0), pix(V4L2_PIX_FMT_Y8I, 848, 480, 1696), memory, 0).padding_x, 0u);
    EXPECT_EQ(frame_of(dequeued(0, 1, 0), pix(V4L2_PIX_FMT_NV12, 1280, 720, 1280), memory, 0).padding_x, 0u);
    EXPECT_EQ(frame_of(dequeued(0, 1, 0), pix(V4L2_PIX_FMT_NV12, 1272, 720, 1280), memory, 0).padding_x, 8u);
}

TEST(Mapping, FrameOfACompressedBuffer)
{
    std::vector<uint8_t> memory(1 << 20);
    Frame const frame = frame_of(dequeued(0, 123456, V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC), pix(V4L2_PIX_FMT_MJPEG, 1280, 720, 0), memory, 0);
    EXPECT_EQ(frame.size, 123456u);
    EXPECT_EQ(frame.pixel_format, pfnc::JPEG);
    EXPECT_EQ(frame.block_id, 1u);
}

TEST(Mapping, ErrorFlagMeansMissingPackets)
{
    std::vector<uint8_t> memory(16);
    Frame const frame = frame_of(dequeued(3, 16, V4L2_BUF_FLAG_ERROR | V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC), pix(V4L2_PIX_FMT_GREY, 4, 4, 4), memory, 3);
    EXPECT_EQ(frame.status, FrameStatus::missing_packets);
    EXPECT_EQ(frame.size, 16u);
}

TEST(Mapping, OnlyAMonotonicTimestampIsKept)
{
    std::vector<uint8_t> memory(16);
    v4l2_pix_format const format = pix(V4L2_PIX_FMT_GREY, 4, 4, 4);
    EXPECT_EQ(frame_of(dequeued(0, 16, V4L2_BUF_FLAG_TIMESTAMP_UNKNOWN), format, memory, 0).device_timestamp, 0ns);
    EXPECT_EQ(frame_of(dequeued(0, 16, V4L2_BUF_FLAG_TIMESTAMP_COPY), format, memory, 0).device_timestamp, 0ns);
}
