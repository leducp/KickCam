#ifndef KICKCAM_REALSENSE_DEVICE_H
#define KICKCAM_REALSENSE_DEVICE_H

#include <memory>
#include <string_view>

#include "kickcam/Device.h"
#include "kickcam/Error.h"
#include "kickcam/realsense/Calibration.h"

namespace kickcam::realsense
{
    // Adds the RealSense depth extension controls to UVC features. Depth and infrared share the same controls.
    class Device : public kickcam::Device
    {
    public:
        // Opens a capture node as uvc::Device::open does, with the same errors. Returns Errc::not_available for an
        // unsupported RealSense device, Errc::busy at once while the depth unit applies a value.
        static result<std::unique_ptr<Device>> open(std::string_view id);

        // Hardware monitor data read at open, Errc::busy when a reply was not ready. Without it, DeviceFirmwareVersion and
        // depth Scan3d features are absent.
        virtual result<void> monitor_status() const = 0;

        // Reads calibration from the hardware monitor. Calibration::color contains this source's frame-size intrinsics
        // only for a colour source. Returns Errc::device_error for a refused command or Errc::protocol_error for a
        // malformed reply or CRC mismatch. Errc::busy at once while a reply is not ready: calling again from ready_at()
        // resumes the read.
        virtual result<Calibration> calibration() = 0;
    };
}

#endif
