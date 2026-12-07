#ifndef KICKCAM_REALSENSE_ROLE_H
#define KICKCAM_REALSENSE_ROLE_H

#include "kickcam/Error.h"
#include "uvc/Model.h"

namespace kickcam::realsense
{
    enum class Role
    {
        depth,
        infrared,
        color,
    };

    // From the formats the source offers, as on the D455; fails with Errc::not_available for formats that decide none.
    result<Role> role_of(uvc::Model const& model);
}

#endif
