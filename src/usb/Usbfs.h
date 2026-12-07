#ifndef KICKCAM_USB_USBFS_H
#define KICKCAM_USB_USBFS_H

#include <cstddef>
#include <memory>
#include <span>
#include <string>

#include "kickcam/Error.h"
#include "usb/Usb.h"

namespace kickcam::usb
{
    // Opens a device node, as /dev/bus/usb/004/003, and claims the interfaces; configure first sets the configuration.
    // An empty list claims nothing, enough for string descriptor reads.
    // Fails with Errc::access_denied when the OS refuses the node or another process holds an interface.
    result<std::unique_ptr<Usb>> open_usbfs(std::string const& path, uint8_t configuration,
                                            std::span<uint8_t const> interfaces, bool configure);

    // Errc for the errno of a USB system call or transfer; other errno values keep the system category.
    std::error_code usb_error(int error);

    // The usbfs memory budget shared by all processes in bytes: 0 when the kernel sets no limit, the kernel's default
    // when the parameter cannot be read.
    std::size_t usbfs_limit();
}

#endif
