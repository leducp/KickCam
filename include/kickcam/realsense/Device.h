#ifndef KICKCAM_REALSENSE_DEVICE_H
#define KICKCAM_REALSENSE_DEVICE_H

#include <memory>
#include <string_view>

#include "kickcam/Device.h"
#include "kickcam/Error.h"
#include "kickcam/realsense/Calibration.h"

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

        // What the hardware monitor answered at open. Without it, the source lacks DeviceFirmwareVersion and the depth
        // source its Scan3d features.
        virtual result<void> monitor_status() const = 0;

        // Reads the calibration now, through the device's hardware monitor. Calibration::color holds the intrinsics of
        // this source's frame sizes when it is the colour source, none otherwise. Fails with Errc::device_error when the
        // device refuses a command, Errc::protocol_error on a malformed reply or a table whose CRC does not match.
        virtual result<Calibration> calibration() = 0;
    };
}

#endif
