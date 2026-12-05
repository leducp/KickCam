#include <gtest/gtest.h>

#include <linux/videodev2.h>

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
