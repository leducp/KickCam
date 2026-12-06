#ifndef KICKCAM_USB_USBFS_H
#define KICKCAM_USB_USBFS_H

#include <memory>
#include <string>

#include "kickcam/Error.h"
#include "usb/Usb.h"

namespace kickcam::usb
{
    // Opens a device node, as /dev/bus/usb/004/003, and claims the interface; configure first sets the configuration.
    // Fails with Errc::access_denied when the OS refuses the node or another process holds the interface.
    result<std::unique_ptr<Usb>> open_usbfs(std::string const& path, uint8_t configuration, uint8_t interface, bool configure);

    // Errc for the errno of a USB system call or transfer; other errno values keep the system category.
    std::error_code usb_error(int error);
}

#endif
