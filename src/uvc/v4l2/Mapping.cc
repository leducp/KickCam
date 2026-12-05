#include <linux/videodev2.h>

#include "kickcam/PixelFormat.h"
#include "uvc/v4l2/Mapping.h"

namespace kickcam::uvc::v4l2
{
    Meaning meaning_of(uint32_t id, ControlType type)
    {
        Meaning meaning = Meaning::none;
        ControlType expected = ControlType::integer;
        switch (id)
        {
            case V4L2_CID_EXPOSURE_ABSOLUTE:
            {
                meaning = Meaning::exposure_time_100us;
                break;
            }
            case V4L2_CID_EXPOSURE_AUTO:
            {
                meaning = Meaning::exposure_auto;
                expected = ControlType::menu;
                break;
            }
            case V4L2_CID_GAIN:
            {
                meaning = Meaning::gain;
                break;
            }
            case V4L2_CID_AUTOGAIN:
            {
                meaning = Meaning::gain_auto;
                expected = ControlType::boolean;
                break;
            }
            case V4L2_CID_AUTO_WHITE_BALANCE:
            {
                meaning = Meaning::white_balance_auto;
                expected = ControlType::boolean;
                break;
            }
            case V4L2_CID_GAMMA:
            {
                meaning = Meaning::gamma_x100;
                break;
            }
            default:
            {
                return Meaning::none;
            }
        }
        if (type != expected)
        {
            return Meaning::none;
        }
        return meaning;
    }

    uint32_t pixel_format_of(uint32_t fourcc)
    {
        switch (fourcc)
        {
            case V4L2_PIX_FMT_GREY:    { return pfnc::Mono8; }
            case V4L2_PIX_FMT_Y16:     { return pfnc::Mono16; }
            case V4L2_PIX_FMT_SGRBG8:  { return pfnc::BayerGR8; }
            case V4L2_PIX_FMT_SRGGB8:  { return pfnc::BayerRG8; }
            case V4L2_PIX_FMT_SGBRG8:  { return pfnc::BayerGB8; }
            case V4L2_PIX_FMT_SBGGR8:  { return pfnc::BayerBG8; }
            case V4L2_PIX_FMT_SGRBG12: { return pfnc::BayerGR12; }
            case V4L2_PIX_FMT_SRGGB12: { return pfnc::BayerRG12; }
            case V4L2_PIX_FMT_SGBRG12: { return pfnc::BayerGB12; }
            case V4L2_PIX_FMT_SBGGR12: { return pfnc::BayerBG12; }
            case V4L2_PIX_FMT_RGB24:   { return pfnc::RGB8; }
            case V4L2_PIX_FMT_BGR24:   { return pfnc::BGR8; }
            case V4L2_PIX_FMT_YUYV:    { return pfnc::YUV422_8; }
            case V4L2_PIX_FMT_UYVY:    { return pfnc::YUV422_8_UYVY; }
            case V4L2_PIX_FMT_NV12:    { return pfnc::YCbCr420_8_YY_CbCr_Semiplanar; }
            case V4L2_PIX_FMT_Z16:     { return pfnc::Coord3D_C16; }
            case V4L2_PIX_FMT_MJPEG:   { return pfnc::JPEG; }
            default:                   { return 0; }
        }
    }
}
