#ifndef KICKCAM_UVC_DEVICE_H
#define KICKCAM_UVC_DEVICE_H

#include <memory>
#include <string>
#include <string_view>

#include "kickcam/Error.h"
#include "kickcam/genapi/Port.h"

namespace kickcam::uvc
{
    // Virtual registers over a source's controls, formats, frame sizes and frame intervals, described by a generated
    // SFNC XML. Format registers are locked while acquiring.
    class Device : public genapi::Port
    {
    public:
        // id: a V4L2 capture node, as Discovered::id or one of its /dev/v4l links. Fails with Errc::access_denied
        // when the OS refuses the node, Errc::device_lost when it is gone, Errc::not_available when it does not
        // capture video.
        static result<std::unique_ptr<Device>> open(std::string_view id);

        virtual result<std::string> xml() = 0;
    };
}

#endif
