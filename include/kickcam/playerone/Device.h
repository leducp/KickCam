#ifndef KICKCAM_PLAYERONE_DEVICE_H
#define KICKCAM_PLAYERONE_DEVICE_H

#include <memory>
#include <string_view>

#include "kickcam/Device.h"
#include "kickcam/Error.h"
#include "kickcam/Opening.h"

namespace kickcam::playerone
{
    // SFNC features map to camera settings. Gain, BlackLevel and BalanceRatio take effect immediately. Other settings
    // apply at AcquisitionStart and stay locked during acquisition.
    class Device : public kickcam::Device
    {
    public:
        // Opens Discovered::id and powers the sensor up. Returns Errc::access_denied for denied access or a camera in use,
        // Errc::device_lost if unplugged, or Errc::not_available for an unsupported Player One camera. The opening wakes
        // the sensor 5 ms later and yields the device.
        static result<std::unique_ptr<Opening<Device>>> open(std::string_view id);
    };
}

#endif
