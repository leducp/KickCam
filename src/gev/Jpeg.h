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

    // Walks the marker segments of a JPEG stream from SOI to its first frame header (SOF0 to SOF15). protocol_error
    // without SOI, a frame header with a width and a height (no DNL), or the EOI scanned for, or on a segment cut short.
    result<Image> parse(std::span<uint8_t const> data, Scan scan);
}

#endif
