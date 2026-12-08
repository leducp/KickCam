#ifndef KICKCAM_SYSFS_ATTRIBUTE_H
#define KICKCAM_SYSFS_ATTRIBUTE_H

#include <filesystem>
#include <string>

#include "kickcam/Error.h"

namespace kickcam
{
    // Returns the first line without trailing blanks, or an empty string for a missing attribute.
    std::string attribute(std::filesystem::path const& path);

    // Returns -1 for a missing or malformed hex attribute.
    int hex_attribute(std::filesystem::path const& path);

    // Returns -1 for a missing or malformed decimal attribute.
    int decimal_attribute(std::filesystem::path const& path);

    // Finds the node's sysfs directory. Returns Errc::device_lost for a missing node or Errc::not_available for a node
    // that is not a character device.
    result<std::filesystem::path> char_device(std::string const& node);
}

#endif
