#ifndef KICKCAM_U3V_USB_DEVICE_H
#define KICKCAM_U3V_USB_DEVICE_H

#include <memory>

#include "kickcam/Error.h"
#include "kickcam/u3v/Device.h"
#include "u3v/Descriptors.h"
#include "usb/Usb.h"

namespace kickcam::u3v
{
    // The open sequence on a function whose interfaces usb claimed. Also fails with Errc::protocol_error when the
    // device's maximum command size cannot hold a READMEM or its maximum acknowledge size any data.
    result<std::unique_ptr<Device>> open_device(std::unique_ptr<usb::Usb> usb, Function const& function);
}

#endif
