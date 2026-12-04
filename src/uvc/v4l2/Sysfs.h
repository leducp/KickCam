#ifndef KICKCAM_UVC_V4L2_SYSFS_H
#define KICKCAM_UVC_V4L2_SYSFS_H

#include <cstddef>
#include <filesystem>
#include <string>

#include "kickcam/DeviceInfo.h"

// What sysfs tells about a video node. node is its class directory, as /sys/dev/char/81:0, whose device link leads to
// the USB video control interface of a UVC camera.
namespace kickcam::uvc::v4l2
{
    // Manufacturer, product, serial number and bcdDevice of the USB device; empty strings for another bus.
    DeviceInfo usb_info(std::filesystem::path const& node);

    // The name of the stream-th video streaming interface of the node's function, else of its video control interface,
    // without the product name it often starts with. Empty when the device names neither.
    std::string source_of(std::filesystem::path const& node, std::size_t stream);
}

#endif
