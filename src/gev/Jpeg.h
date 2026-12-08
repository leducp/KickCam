#ifndef KICKCAM_GEV_JPEG_H
#define KICKCAM_GEV_JPEG_H

#include <cstddef>
#include <cstdint>
#include <span>

#include "kickcam/Error.h"

namespace kickcam::gev::jpeg
{
    enum class Scan
    {
        headers, // up to the frame header
        to_eoi,  // on through the scans to the EOI marker
    };

    struct Image
    {
        uint32_t width;
        uint32_t height;
        uint8_t components;
        std::size_t size; // through EOI; with Scan::headers, the size of the data given
    };

    // Reads JPEG marker segments from SOI. Returns protocol_error for a truncated segment, missing SOI or frame
    // dimensions (DNL unsupported), or missing EOI when requested.
    result<Image> parse(std::span<uint8_t const> data, Scan scan);
}

#endif
