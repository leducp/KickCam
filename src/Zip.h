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
    constexpr std::size_t MAX_XML_SIZE = std::size_t{64} << 20;

    // Extracts the first stored or deflated ZIP entry, up to MAX_XML_SIZE. Returns Errc::invalid_archive on failure.
    result<std::string> unzip(std::span<uint8_t const> archive);
}

#endif
