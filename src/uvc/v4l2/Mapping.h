#ifndef KICKCAM_UVC_V4L2_MAPPING_H
#define KICKCAM_UVC_V4L2_MAPPING_H

#include <linux/videodev2.h>

#include <cstdint>
#include <span>
#include <string_view>

#include "kickcam/Frame.h"
#include "uvc/Model.h"

namespace kickcam::uvc::v4l2
{
    enum class Driver
    {
        other,
        uvc,   // "uvcvideo"
        tegra, // NVIDIA Jetson capture, "tegra-video"
    };

    Driver driver_of(std::string_view name);

    // Meaning::none unless the control has the type the meaning implies.
    Meaning meaning_of(uint32_t id, ControlType type, Driver driver);

    // True for a control the driver ignores until the sensor streams.
    bool streaming_only(uint32_t id, Driver driver);

    // PFNC value of a V4L2 fourcc, 0 when PFNC has none.
    uint32_t pixel_format_of(uint32_t fourcc, Driver driver);

    // Extends the V4L2 sequence across wrap and adds 1. Pass the previous block ID, or 0 after STREAMON.
    uint64_t block_id_of(uint64_t previous, uint32_t sequence);

    // Takes capture_timestamp and capture_event from a monotonic driver timestamp; leaves device_timestamp at 0. The
    // caller sets host_timestamp and supplies the full payload in buffer.
    Frame frame_of(v4l2_buffer const& dequeued, v4l2_pix_format const& format, Driver driver, std::span<uint8_t> buffer,
                   uint64_t previous);
}

#endif
