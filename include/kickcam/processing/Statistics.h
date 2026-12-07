#ifndef KICKCAM_PROCESSING_STATISTICS_H
#define KICKCAM_PROCESSING_STATISTICS_H

#include <array>
#include <cstddef>
#include <cstdint>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"

namespace kickcam::processing
{
    constexpr std::size_t ZONES = 8; // along each axis

    // Sums over the 2x2 cells of a raw Bayer frame, one cell in four along each axis, in samples above black.
    struct Statistics
    {
        uint32_t range{}; // white minus black, in samples
        // Per zone, row-major: the red, green and blue of the cells neither dark nor saturated, and their count. A cell
        // is dark when its green is under 2% of the range, saturated when one of its samples is over 95%.
        std::array<std::array<uint64_t, 3>, ZONES * ZONES> sums{};
        std::array<uint64_t, ZONES * ZONES> cells{};
        // The luminance (red + 2 green + blue) / 4 of every cell sampled.
        uint64_t level{};
        uint64_t sampled{};
    };

    // Adds the cells whose top row is in [first, last) to `statistics`: calls over rows that partition the image add
    // up to a single call. black and white as in Settings. not_implemented for a frame that is not Bayer; out_of_range
    // for one whose payload does not hold the image.
    result<void> accumulate(Frame const& frame, float black, float white, uint32_t first, uint32_t last,
                            Statistics& statistics);

    // The red, green and blue gains that make the zones' sums grey, green 1. out_of_range without red or blue.
    result<std::array<float, 3>> grey_world(Statistics const& statistics);

    // The mean luminance, as a fraction of the range. out_of_range without a cell.
    result<double> mean_level(Statistics const& statistics);
}

#endif
