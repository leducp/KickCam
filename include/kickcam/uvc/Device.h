#ifndef KICKCAM_UVC_DEVICE_H
#define KICKCAM_UVC_DEVICE_H

#include <memory>
#include <string_view>

#include "kickcam/Device.h"
#include "kickcam/Error.h"

namespace kickcam::uvc
{
    // Generated SFNC features expose controls, formats, frame sizes and intervals. Format registers stay locked during
    // acquisition.
    class Device : public kickcam::Device
    {
    public:
        // Opens a V4L2 capture node or /dev/v4l link. Returns Errc::access_denied for denied access, Errc::device_lost
        // if the node is gone, or Errc::not_available for a node without video capture.
        static result<std::unique_ptr<Device>> open(std::string_view id);
    };
}

#endif
