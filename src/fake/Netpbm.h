#ifndef KICKCAM_FAKE_NETPBM_H
#define KICKCAM_FAKE_NETPBM_H

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "kickcam/Error.h"

namespace kickcam::fake
{
    // A binary PGM (P5) or PPM (P6) image.
    struct Netpbm
    {
        uint32_t channels; // 1 for PGM, 3 for PPM
        uint32_t width;
        uint32_t height;
        uint32_t maxval;
        std::vector<std::string> comments; // header comments without '#' and surrounding blanks
        std::vector<uint16_t> samples;     // rows from the top, channels interleaved
    };

    // Errc::invalid_parameter with the problem in the detail. Ignores bytes after the raster.
    result<Netpbm> parse_netpbm(std::span<uint8_t const> bytes);
}

#endif
