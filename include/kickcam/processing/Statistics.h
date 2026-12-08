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

    // Samples one 2x2 Bayer cell in four along each axis. Sums use sample units above black.
    struct Statistics
    {
        uint32_t range{}; // white minus black, in samples
        // Row-major zones count cells and sum RGB. Exclude cells with green below 2% of the range or any sample above
        // 95%.
        std::array<std::array<uint64_t, 3>, ZONES * ZONES> sums{};
        std::array<uint64_t, ZONES * ZONES> cells{};
        // The luminance (red + 2 green + blue) / 4 of every cell sampled.
        uint64_t level{};
        uint64_t sampled{};
    };

    // Adds cells with top rows in [first, last). Disjoint row partitions sum to the whole frame. Black and white use
    // Settings units. Returns not_implemented for non-Bayer frames or out_of_range for short payloads.
    result<void> accumulate(Frame const& frame, float black, float white, uint32_t first, uint32_t last,
                            Statistics& statistics);

    // Returns RGB gains that make the zone sums grey, with green fixed at 1. Returns out_of_range without red or blue.
    result<std::array<float, 3>> grey_world(Statistics const& statistics);

    // Returns mean luminance as a fraction of the range, or out_of_range without samples.
    result<double> mean_level(Statistics const& statistics);
}

#endif
