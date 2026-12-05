#ifndef KICKCAM_UVC_V4L2_MAPPING_H
#define KICKCAM_UVC_V4L2_MAPPING_H

#include <cstdint>

#include "uvc/Model.h"

namespace kickcam::uvc::v4l2
{
    // Meaning::none unless the control has the type the meaning implies.
    Meaning meaning_of(uint32_t id, ControlType type);

    // PFNC value of a V4L2 fourcc, 0 when PFNC has none.
    uint32_t pixel_format_of(uint32_t fourcc);
}

#endif
