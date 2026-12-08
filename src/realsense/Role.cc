#include <linux/videodev2.h>

#include <algorithm>
#include <cstdint>

#include "realsense/Features.h"
#include "realsense/Role.h"

namespace kickcam::realsense
{
    namespace
    {
        bool offers(uvc::Model const& model, uint32_t fourcc)
        {
            return std::ranges::contains(model.formats, fourcc, &uvc::Format::native);
        }
    }

    result<Role> role_of(uvc::Model const& model)
    {
        if (offers(model, V4L2_PIX_FMT_Z16))
        {
            return Role::depth;
        }
        // D455: the infrared source also offers UYVY.
        if (offers(model, V4L2_PIX_FMT_GREY) or offers(model, V4L2_PIX_FMT_Y8I) or offers(model, V4L2_PIX_FMT_Y12I))
        {
            return Role::infrared;
        }
        if (offers(model, V4L2_PIX_FMT_YUYV))
        {
            return Role::color;
        }
        return make_unexpected(Errc::not_available);
    }

    uvc::Model model_of(uvc::Model node, Role role)
    {
        node.gain_locked_by_auto_exposure = role == Role::color;
        node.reserved.assign(FEATURE_NAMES.begin(), FEATURE_NAMES.end());
        return node;
    }
}
