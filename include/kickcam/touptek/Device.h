#ifndef KICKCAM_TOUPTEK_DEVICE_H
#define KICKCAM_TOUPTEK_DEVICE_H

#include <memory>
#include <string_view>

#include "kickcam/Device.h"
#include "kickcam/Error.h"
#include "kickcam/Opening.h"

namespace kickcam::touptek
{
    // SFNC features map to camera settings. ExposureTime, Gain and BlackLevel apply during acquisition. Other settings
    // apply at AcquisitionStart and stay locked during acquisition.
    class Device : public kickcam::Device
    {
    public:
        // Opens Discovered::id and resets the camera. Returns Errc::access_denied for denied access or a camera in use,
        // Errc::device_lost if unplugged, or Errc::not_available for an unsupported Touptek camera. The opening reads
        // the identity 100 ms later and yields the device; Errc::protocol_error when the camera rejected the key.
        static result<std::unique_ptr<Opening<Device>>> open(std::string_view id);
    };
}

#endif
