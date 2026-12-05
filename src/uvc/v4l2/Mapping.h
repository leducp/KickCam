#ifndef KICKCAM_UVC_V4L2_MAPPING_H
#define KICKCAM_UVC_V4L2_MAPPING_H

#include <linux/videodev2.h>

#include <cstdint>
#include <span>

#include "kickcam/Frame.h"
#include "uvc/Model.h"

namespace kickcam::uvc::v4l2
{
    // Meaning::none unless the control has the type the meaning implies.
    Meaning meaning_of(uint32_t id, ControlType type);

    // PFNC value of a V4L2 fourcc, 0 when PFNC has none.
    uint32_t pixel_format_of(uint32_t fourcc);

    // The V4L2 sequence + 1, widened to 64 bits across its wrap. previous: the block id of the frame before, 0 for
    // the first since STREAMON.
    uint64_t block_id_of(uint64_t previous, uint32_t sequence);

    // The frame a dequeued buffer holds, in format, with the whole payload in buffer. host_timestamp is left to the
    // caller.
    Frame frame_of(v4l2_buffer const& dequeued, v4l2_pix_format const& format, std::span<uint8_t> buffer, uint64_t previous);
}

#endif
