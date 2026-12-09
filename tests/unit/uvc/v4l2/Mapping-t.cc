#include <gtest/gtest.h>

#include <linux/videodev2.h>

#include <ctime>

#include <vector>

#include "kickcam/PixelFormat.h"
#include "uvc/v4l2/Mapping.h"

using namespace kickcam;
using namespace kickcam::uvc;
using namespace kickcam::uvc::v4l2;

TEST(Mapping, ControlsWithAnSfncMeaning)
{
    EXPECT_EQ(meaning_of(V4L2_CID_EXPOSURE_ABSOLUTE, ControlType::integer, Driver::other), Meaning::exposure_time_100us);
    EXPECT_EQ(meaning_of(V4L2_CID_EXPOSURE_AUTO, ControlType::menu, Driver::other), Meaning::exposure_auto);
    EXPECT_EQ(meaning_of(V4L2_CID_GAIN, ControlType::integer, Driver::other), Meaning::gain);
    EXPECT_EQ(meaning_of(V4L2_CID_AUTOGAIN, ControlType::boolean, Driver::other), Meaning::gain_auto);
    EXPECT_EQ(meaning_of(V4L2_CID_AUTO_WHITE_BALANCE, ControlType::boolean, Driver::other), Meaning::white_balance_auto);
    EXPECT_EQ(meaning_of(V4L2_CID_GAMMA, ControlType::integer, Driver::other), Meaning::gamma_x100);
    EXPECT_EQ(meaning_of(V4L2_CID_FOCUS_AUTO, ControlType::boolean, Driver::other), Meaning::focus_auto);
    EXPECT_EQ(meaning_of(V4L2_CID_IRIS_ABSOLUTE, ControlType::integer, Driver::uvc), Meaning::iris_x100);
}

TEST(Mapping, OtherControlsHaveNoMeaning)
{
    EXPECT_EQ(meaning_of(V4L2_CID_BRIGHTNESS, ControlType::integer, Driver::other), Meaning::none);
    EXPECT_EQ(meaning_of(V4L2_CID_EXPOSURE, ControlType::integer, Driver::other), Meaning::none);
    EXPECT_EQ(meaning_of(V4L2_CID_FOCUS_ABSOLUTE, ControlType::integer, Driver::uvc), Meaning::none);
    EXPECT_EQ(meaning_of(V4L2_CID_IRIS_ABSOLUTE, ControlType::integer, Driver::other), Meaning::none);
}

TEST(Mapping, AMeaningNeedsItsType)
{
    EXPECT_EQ(meaning_of(V4L2_CID_GAIN, ControlType::integer64, Driver::other), Meaning::none);
    EXPECT_EQ(meaning_of(V4L2_CID_EXPOSURE_AUTO, ControlType::integer, Driver::other), Meaning::none);
    EXPECT_EQ(meaning_of(V4L2_CID_AUTOGAIN, ControlType::menu, Driver::other), Meaning::none);
    EXPECT_EQ(meaning_of(V4L2_CID_EXPOSURE_ABSOLUTE, ControlType::integer_menu, Driver::other), Meaning::none);
}

TEST(Mapping, TegraExposureAndGainHaveAnSfncMeaning)
{
    constexpr uint32_t GAIN = 0x009A2009;
    constexpr uint32_t EXPOSURE = 0x009A200A;
    constexpr uint32_t FRAME_RATE = 0x009A200B;
    EXPECT_EQ(meaning_of(EXPOSURE, ControlType::integer64, Driver::tegra), Meaning::exposure_time_us);
    EXPECT_EQ(meaning_of(GAIN, ControlType::integer64, Driver::tegra), Meaning::gain);
    EXPECT_EQ(meaning_of(FRAME_RATE, ControlType::integer64, Driver::tegra), Meaning::none);
    EXPECT_EQ(meaning_of(EXPOSURE, ControlType::integer, Driver::tegra), Meaning::none);
    EXPECT_EQ(meaning_of(EXPOSURE, ControlType::integer64, Driver::other), Meaning::none);
    EXPECT_EQ(meaning_of(GAIN, ControlType::integer64, Driver::other), Meaning::none);
    EXPECT_EQ(meaning_of(V4L2_CID_GAIN, ControlType::integer, Driver::tegra), Meaning::gain);
}

TEST(Mapping, TegraSensorControlsApplyOnlyWhileStreaming)
{
    constexpr uint32_t HDR_ENABLE = 0x009A2004;
    constexpr uint32_t SENSOR_MODE = 0x009A2008;
    constexpr uint32_t GAIN = 0x009A2009;
    constexpr uint32_t EXPOSURE = 0x009A200A;
    constexpr uint32_t FRAME_RATE = 0x009A200B;
    constexpr uint32_t BYPASS_MODE = 0x009A2064;
    EXPECT_TRUE(streaming_only(GAIN, Driver::tegra));
    EXPECT_TRUE(streaming_only(EXPOSURE, Driver::tegra));
    EXPECT_TRUE(streaming_only(FRAME_RATE, Driver::tegra));
    EXPECT_FALSE(streaming_only(HDR_ENABLE, Driver::tegra));
    EXPECT_FALSE(streaming_only(SENSOR_MODE, Driver::tegra));
    EXPECT_FALSE(streaming_only(BYPASS_MODE, Driver::tegra));
    EXPECT_FALSE(streaming_only(V4L2_CID_GAIN, Driver::tegra));
    EXPECT_FALSE(streaming_only(GAIN, Driver::uvc));
}

TEST(Mapping, DriverFromItsName)
{
    EXPECT_EQ(driver_of("tegra-video"), Driver::tegra);
    EXPECT_EQ(driver_of("uvcvideo"), Driver::uvc);
    EXPECT_EQ(driver_of("vivid"), Driver::other);
}

TEST(Mapping, FourccToPfnc)
{
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_GREY, Driver::other), pfnc::Mono8);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_Y16, Driver::other), pfnc::Mono16);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_SBGGR8, Driver::other), pfnc::BayerBG8);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_SRGGB12, Driver::other), pfnc::BayerRG12);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_RGB24, Driver::other), pfnc::RGB8);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_BGR24, Driver::other), pfnc::BGR8);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_YUYV, Driver::other), pfnc::YCbCr601_422_8);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_UYVY, Driver::other), pfnc::YCbCr601_422_8_CbYCrY);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_NV12, Driver::other), pfnc::YCbCr420_8_YY_CbCr_Semiplanar);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_Z16, Driver::other), pfnc::Coord3D_C16);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_MJPEG, Driver::other), pfnc::JPEG);
}

TEST(Mapping, TegraRawBayerIsSixteenBits)
{
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_SBGGR12, Driver::tegra), pfnc::BayerBG16);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_SGBRG12, Driver::tegra), pfnc::BayerGB16);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_SGRBG12, Driver::tegra), pfnc::BayerGR16);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_SRGGB12, Driver::tegra), pfnc::BayerRG16);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_SBGGR10, Driver::tegra), pfnc::BayerBG16);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_SRGGB10, Driver::tegra), pfnc::BayerRG16);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_SBGGR8, Driver::tegra), pfnc::BayerBG8);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_UYVY, Driver::tegra), pfnc::YCbCr601_422_8_CbYCrY);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_SBGGR12, Driver::other), pfnc::BayerBG12);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_SBGGR10, Driver::other), 0u);
}

TEST(Mapping, UnknownFourccHasNoPfnc)
{
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_Y8I, Driver::other), 0u);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_Y12I, Driver::other), 0u);
    EXPECT_EQ(pixel_format_of(V4L2_PIX_FMT_H264, Driver::other), 0u);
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
    EXPECT_EQ(block_id_of(7, 9), 10u);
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
    Frame const frame = frame_of(dequeued(41, 614400, V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC), pix(V4L2_PIX_FMT_YUYV, 640, 480, 1280), Driver::other, memory, 41);
    EXPECT_EQ(frame.buffer.data(), memory.data());
    EXPECT_EQ(frame.buffer.size(), memory.size());
    EXPECT_EQ(frame.size, 614400u);
    EXPECT_EQ(frame.status, FrameStatus::complete);
    EXPECT_EQ(frame.block_id, 42u);
    EXPECT_EQ(frame.pixel_format, pfnc::YCbCr601_422_8);
    EXPECT_EQ(frame.width, 640u);
    EXPECT_EQ(frame.height, 480u);
    EXPECT_EQ(frame.offset_x, 0u);
    EXPECT_EQ(frame.offset_y, 0u);
    EXPECT_EQ(frame.padding_x, 0u);
    EXPECT_EQ(frame.padding_y, 0u);
    EXPECT_EQ(frame.device_timestamp, 0ns);
    EXPECT_EQ(frame.capture_timestamp, steady_clock::time_point{12s + 345678us});
    EXPECT_EQ(frame.capture_event, CaptureEvent::end_of_frame);
}

TEST(Mapping, StartOfExposureTimestamp)
{
    std::vector<uint8_t> memory(16);
    uint32_t const flags = V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC | V4L2_BUF_FLAG_TSTAMP_SRC_SOE;
    Frame const frame = frame_of(dequeued(0, 16, flags), pix(V4L2_PIX_FMT_GREY, 4, 4, 4), Driver::uvc, memory, 0);
    EXPECT_EQ(frame.capture_timestamp, steady_clock::time_point{12s + 345678us});
    EXPECT_EQ(frame.capture_event, CaptureEvent::start_of_exposure);
}

TEST(Mapping, SteadyClockIsTheMonotonicClock)
{
    timespec now{};
    ASSERT_EQ(::clock_gettime(CLOCK_MONOTONIC, &now), 0);
    nanoseconds const monotonic = seconds{now.tv_sec} + nanoseconds{now.tv_nsec};
    EXPECT_LT(abs(steady_clock::now().time_since_epoch() - monotonic), 1s);
}

TEST(Mapping, FramePaddingComesFromTheLineLength)
{
    std::vector<uint8_t> memory(1);
    EXPECT_EQ(frame_of(dequeued(0, 1, 0), pix(V4L2_PIX_FMT_GREY, 422, 240, 448), Driver::other, memory, 0).padding_x, 26u);
    EXPECT_EQ(frame_of(dequeued(0, 1, 0), pix(V4L2_PIX_FMT_Z16, 848, 480, 1696), Driver::other, memory, 0).padding_x, 0u);
    EXPECT_EQ(frame_of(dequeued(0, 1, 0), pix(V4L2_PIX_FMT_MJPEG, 1280, 720, 0), Driver::other, memory, 0).padding_x, 0u);
    EXPECT_EQ(frame_of(dequeued(0, 1, 0), pix(V4L2_PIX_FMT_Y8I, 848, 480, 1696), Driver::other, memory, 0).padding_x, 0u);
    EXPECT_EQ(frame_of(dequeued(0, 1, 0), pix(V4L2_PIX_FMT_NV12, 1280, 720, 1280), Driver::other, memory, 0).padding_x, 0u);
    EXPECT_EQ(frame_of(dequeued(0, 1, 0), pix(V4L2_PIX_FMT_NV12, 1272, 720, 1280), Driver::other, memory, 0).padding_x, 8u);
}

TEST(Mapping, FrameOfACompressedBuffer)
{
    std::vector<uint8_t> memory(1 << 20);
    Frame const frame = frame_of(dequeued(0, 123456, V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC), pix(V4L2_PIX_FMT_MJPEG, 1280, 720, 0), Driver::other, memory, 0);
    EXPECT_EQ(frame.size, 123456u);
    EXPECT_EQ(frame.pixel_format, pfnc::JPEG);
    EXPECT_EQ(frame.block_id, 1u);
}

TEST(Mapping, ErrorFlagMeansMissingPackets)
{
    std::vector<uint8_t> memory(16);
    Frame const frame = frame_of(dequeued(3, 16, V4L2_BUF_FLAG_ERROR | V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC), pix(V4L2_PIX_FMT_GREY, 4, 4, 4), Driver::other, memory, 3);
    EXPECT_EQ(frame.status, FrameStatus::missing_packets);
    EXPECT_EQ(frame.size, 16u);
}

TEST(Mapping, OnlyAMonotonicTimestampIsKept)
{
    std::vector<uint8_t> memory(16);
    v4l2_pix_format const format = pix(V4L2_PIX_FMT_GREY, 4, 4, 4);
    for (uint32_t const flags : {V4L2_BUF_FLAG_TIMESTAMP_UNKNOWN, V4L2_BUF_FLAG_TIMESTAMP_COPY | V4L2_BUF_FLAG_TSTAMP_SRC_SOE})
    {
        Frame const frame = frame_of(dequeued(0, 16, flags), format, Driver::other, memory, 0);
        EXPECT_EQ(frame.capture_timestamp, steady_clock::time_point{});
        EXPECT_EQ(frame.capture_event, CaptureEvent::unknown);
        EXPECT_EQ(frame.device_timestamp, 0ns);
    }
}

TEST(Mapping, TegraTimestampIsTheStartOfFrame)
{
    std::vector<uint8_t> memory(16);
    uint32_t const flags = V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC | V4L2_BUF_FLAG_TSTAMP_SRC_EOF;
    Frame const frame = frame_of(dequeued(0, 16, flags), pix(V4L2_PIX_FMT_SBGGR12, 4, 2, 8), Driver::tegra, memory, 0);
    EXPECT_EQ(frame.capture_timestamp, steady_clock::time_point{12s + 345678us});
    EXPECT_EQ(frame.capture_event, CaptureEvent::start_of_frame);
}

TEST(Mapping, TegraFrameIsSixteenBitBayer)
{
    std::vector<uint8_t> memory(16);
    v4l2_pix_format const format = pix(V4L2_PIX_FMT_SBGGR12, 4, 2, 8);
    Frame const frame = frame_of(dequeued(0, 16, V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC), format, Driver::tegra, memory, 0);
    EXPECT_EQ(frame.pixel_format, pfnc::BayerBG16);
    EXPECT_EQ(frame.padding_x, 0u);
    EXPECT_EQ(frame.capture_timestamp, steady_clock::time_point{12s + 345678us});
}
