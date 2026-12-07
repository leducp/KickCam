#ifndef KICKCAM_REALSENSE_ROLE_H
#define KICKCAM_REALSENSE_ROLE_H

#include "kickcam/Error.h"
#include "uvc/Model.h"

namespace kickcam::realsense
{
    enum class Role
    {
        depth,    // gets the Scan3d features
        infrared,
        color,    // gets the colour intrinsics of its frame sizes
    };

    // From the formats the source offers, as on the D455; fails with Errc::not_available for formats that decide none.
    result<Role> role_of(uvc::Model const& model);

    // A source's model. D455: the colour source's firmware refuses gain unless exposure is manual.
    uvc::Model model_of(uvc::Model node, Role role);
}

#endif
