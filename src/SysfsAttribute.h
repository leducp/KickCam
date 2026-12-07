#ifndef KICKCAM_SYSFS_ATTRIBUTE_H
#define KICKCAM_SYSFS_ATTRIBUTE_H

#include <filesystem>
#include <string>

#include "kickcam/Error.h"

namespace kickcam
{
    // The first line of a sysfs attribute, without trailing blanks: some devices pad their strings. Empty when the
    // attribute is missing.
    std::string attribute(std::filesystem::path const& path);

    // A hexadecimal attribute, as idVendor; -1 when missing or malformed.
    int hex_attribute(std::filesystem::path const& path);

    // A decimal attribute, as busnum; -1 when missing or malformed.
    int decimal_attribute(std::filesystem::path const& path);

    // The sysfs directory of a character device node, as /sys/dev/char/189:261. Fails with Errc::device_lost when the
    // node is gone, Errc::not_available when it is not a character device.
    result<std::filesystem::path> char_device(std::string const& node);
}

#endif
