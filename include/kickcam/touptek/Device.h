#ifndef KICKCAM_TOUPTEK_DEVICE_H
#define KICKCAM_TOUPTEK_DEVICE_H

#include <memory>
#include <string_view>

#include "kickcam/Device.h"
#include "kickcam/Error.h"

namespace kickcam::touptek
{
    // Virtual registers over the camera's settings, described by a GenICam XML with SFNC names. Settings other than
    // ExposureTime, Gain and BlackLevel reach the camera at AcquisitionStart and are locked while acquiring.
    class Device : public kickcam::Device
    {
    public:
        // id: a USB device node, as Discovered::id. Fails with Errc::access_denied when the OS refuses the node or
        // another process holds the camera, Errc::device_lost when it is gone, Errc::not_available when it is not a
        // Touptek camera KickCam knows.
        static result<std::unique_ptr<Device>> open(std::string_view id);
    };
}

#endif
