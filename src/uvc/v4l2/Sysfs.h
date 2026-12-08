#ifndef KICKCAM_UVC_V4L2_SYSFS_H
#define KICKCAM_UVC_V4L2_SYSFS_H

#include <cstddef>
#include <filesystem>
#include <string>

#include "kickcam/DeviceInfo.h"

// The sysfs class directory (e.g. /sys/dev/char/81:0) links to the UVC video control interface via device.
namespace kickcam::uvc::v4l2
{
    // Non-USB nodes have empty manufacturer, product, serial and bcdDevice strings.
    DeviceInfo usb_info(std::filesystem::path const& node);

    // Uses the selected streaming interface name, falling back to the control interface. Strips the product prefix and
    // returns an empty string if neither has a name.
    std::string source_of(std::filesystem::path const& node, std::size_t stream);
}

#endif
