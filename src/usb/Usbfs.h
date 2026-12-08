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
    // Optionally sets the configuration before claiming interfaces. An empty list suffices for string descriptors.
    // Returns Errc::access_denied for denied node access or an interface another process holds.
    result<std::unique_ptr<Usb>> open_usbfs(std::string const& path, uint8_t configuration,
                                            std::span<uint8_t const> interfaces, bool configure);

    // Errc for the errno of a USB system call or transfer; other errno values keep the system category.
    std::error_code usb_error(int error);

    // Shared usbfs budget in bytes. Zero means unlimited. An unreadable parameter uses the kernel default.
    std::size_t usbfs_limit();
}

#endif
