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

    // Returns Errc::not_available if the source formats do not identify a D455 role.
    result<Role> role_of(uvc::Model const& model);

    // The D455 colour source accepts gain writes only in manual exposure mode. Reserves the RealSense feature names.
    uvc::Model model_of(uvc::Model node, Role role);
}

#endif
