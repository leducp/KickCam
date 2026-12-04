#ifndef KICKCAM_ZIP_H
#define KICKCAM_ZIP_H

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <system_error>

#include "kickcam/Error.h"

namespace kickcam
{
    // Far above any GenICam XML: bounds what the sizes a device reports can make us allocate.
    constexpr std::size_t MAX_XML_SIZE = std::size_t{64} << 20;

    // The first file of a zip archive, stored or deflated, up to MAX_XML_SIZE. Fails with Errc::invalid_archive.
    result<std::string> unzip(std::span<uint8_t const> archive);
}

#endif
