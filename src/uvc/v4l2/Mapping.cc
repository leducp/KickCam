#include <linux/videodev2.h>

#include "kickcam/PixelFormat.h"
#include "uvc/v4l2/Mapping.h"

namespace kickcam::uvc::v4l2
{
    namespace
    {
        // NVIDIA's camera controls, TEGRA_CAMERA_CID_*.
        constexpr uint32_t TEGRA_BASE = 0x009A2000;
        constexpr uint32_t TEGRA_HDR_ENABLE = TEGRA_BASE + 4;
        constexpr uint32_t TEGRA_SENSOR_MODE = TEGRA_BASE + 8;
        constexpr uint32_t TEGRA_GAIN = TEGRA_BASE + 9;
        constexpr uint32_t TEGRA_EXPOSURE = TEGRA_BASE + 10;
        constexpr uint32_t TEGRA_VI = TEGRA_BASE + 70; // test pattern and VI controls from here
    }

    Driver driver_of(std::string_view name)
    {
        if (name == "uvcvideo")
        {
            return Driver::uvc;
        }
        if (name == "tegra-video")
        {
            return Driver::tegra;
        }
        return Driver::other;
    }

    // tegracam (L4T R39.2, tegracam_ctrls.c) reports success without programming a powered-off sensor, and STREAMON
    // then writes the mode table. It only stores the mode ID and HDR switch, for the next start.
    bool streaming_only(uint32_t id, Driver driver)
    {
        return driver == Driver::tegra and id >= TEGRA_BASE and id < TEGRA_VI and id != TEGRA_HDR_ENABLE and id != TEGRA_SENSOR_MODE;
    }

    Meaning meaning_of(uint32_t id, ControlType type, Driver driver)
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
            case V4L2_CID_FOCUS_AUTO:
            {
                meaning = Meaning::focus_auto;
                expected = ControlType::boolean;
                break;
            }
            // V4L2 leaves the unit undefined; uvcvideo passes UVC's f-number x 100.
            case V4L2_CID_IRIS_ABSOLUTE:
            {
                if (driver != Driver::uvc)
                {
                    return Meaning::none;
                }
                meaning = Meaning::iris_x100;
                break;
            }
            case TEGRA_EXPOSURE:
            {
                if (driver != Driver::tegra)
                {
                    return Meaning::none;
                }
                meaning = Meaning::exposure_time_us;
                expected = ControlType::integer64;
                break;
            }
            case TEGRA_GAIN:
            {
                if (driver != Driver::tegra)
                {
                    return Meaning::none;
                }
                meaning = Meaning::gain;
                expected = ControlType::integer64;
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

    uint32_t pixel_format_of(uint32_t fourcc, Driver driver)
    {
        // Tegra VI puts 10- and 12-bit samples in the high bits of a 16-bit word. V4L2 specifies the low bits.
        if (driver == Driver::tegra)
        {
            switch (fourcc)
            {
                case V4L2_PIX_FMT_SGRBG10:
                case V4L2_PIX_FMT_SGRBG12: { return pfnc::BayerGR16; }
                case V4L2_PIX_FMT_SRGGB10:
                case V4L2_PIX_FMT_SRGGB12: { return pfnc::BayerRG16; }
                case V4L2_PIX_FMT_SGBRG10:
                case V4L2_PIX_FMT_SGBRG12: { return pfnc::BayerGB16; }
                case V4L2_PIX_FMT_SBGGR10:
                case V4L2_PIX_FMT_SBGGR12: { return pfnc::BayerBG16; }
                default:                   { break; }
            }
        }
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
            // V4L2's default quantization for Y'CbCr is limited range; PFNC's YUV422_8 is full range.
            case V4L2_PIX_FMT_YUYV:    { return pfnc::YCbCr601_422_8; }
            case V4L2_PIX_FMT_UYVY:    { return pfnc::YCbCr601_422_8_CbYCrY; }
            case V4L2_PIX_FMT_NV12:    { return pfnc::YCbCr420_8_YY_CbCr_Semiplanar; }
            case V4L2_PIX_FMT_Z16:     { return pfnc::Coord3D_C16; }
            case V4L2_PIX_FMT_MJPEG:   { return pfnc::JPEG; }
            default:                   { return 0; }
        }
    }

    uint64_t block_id_of(uint64_t previous, uint32_t sequence)
    {
        constexpr uint64_t WRAP = uint64_t{1} << 32;
        if (previous == 0)
        {
            return uint64_t{sequence} + 1;
        }
        uint64_t const last = previous - 1;
        uint64_t widened = (last & ~(WRAP - 1)) | sequence;
        if (widened < last)
        {
            widened += WRAP;
        }
        return widened + 1;
    }

    Frame frame_of(v4l2_buffer const& dequeued, v4l2_pix_format const& format, Driver driver, std::span<uint8_t> buffer,
                   uint64_t previous)
    {
        Frame frame{};
        frame.buffer = buffer;
        frame.size = dequeued.bytesused;
        frame.status = FrameStatus::complete;
        if (dequeued.flags & V4L2_BUF_FLAG_ERROR)
        {
            frame.status = FrameStatus::missing_packets;
        }
        frame.block_id = block_id_of(previous, dequeued.sequence);
        frame.pixel_format = pixel_format_of(format.pixelformat, driver);
        frame.width = format.width;
        frame.height = format.height;

        // PFNC packs the bits per pixel in bits 16 to 23; a custom value, as JPEG, has no row layout.
        uint64_t bits = (frame.pixel_format >> 16) & 0xFF;
        if (frame.pixel_format & 0x80000000)
        {
            bits = 0;
        }
        // NV12: bytesperline is the stride of both planes, a luma row being width bytes.
        if (frame.pixel_format == pfnc::YCbCr420_8_YY_CbCr_Semiplanar)
        {
            bits = 8;
        }
        uint64_t const row = uint64_t{format.width} * bits / 8;
        if (bits != 0 and format.bytesperline > row)
        {
            frame.padding_x = static_cast<uint16_t>(format.bytesperline - row);
        }

        // V4L2 monotonic timestamps and steady_clock both read CLOCK_MONOTONIC on Linux.
        if ((dequeued.flags & V4L2_BUF_FLAG_TIMESTAMP_MASK) == V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC)
        {
            nanoseconds const stamp = seconds{dequeued.timestamp.tv_sec} + microseconds{dequeued.timestamp.tv_usec};
            frame.capture_timestamp = steady_clock::time_point{stamp};
            frame.capture_event = CaptureEvent::end_of_frame;
            if ((dequeued.flags & V4L2_BUF_FLAG_TSTAMP_SRC_MASK) == V4L2_BUF_FLAG_TSTAMP_SRC_SOE)
            {
                frame.capture_event = CaptureEvent::start_of_exposure;
            }
            // tegra-video (Jetson Thor, L4T R39.2) flags no source but stamps the VI's start of frame.
            else if (driver == Driver::tegra)
            {
                frame.capture_event = CaptureEvent::start_of_frame;
            }
        }
        return frame;
    }
}
