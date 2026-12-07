#ifndef KICKCAM_REALSENSE_DEVICE_H
#define KICKCAM_REALSENSE_DEVICE_H

#include <memory>
#include <string_view>

#include "kickcam/Device.h"
#include "kickcam/Error.h"

namespace kickcam::realsense
{
    // A source of a RealSense device: the features of uvc::Device, plus the depth function's extension unit controls
    // on the depth and infrared sources. Both sources show the same controls, as the device has them once.
    class Device : public kickcam::Device
    {
    public:
        // id: a capture node, as uvc::Device::open takes. Fails as it does, and with Errc::not_available for a device
        // that is not a supported RealSense.
        static result<std::unique_ptr<Device>> open(std::string_view id);
    };
}

#endif
