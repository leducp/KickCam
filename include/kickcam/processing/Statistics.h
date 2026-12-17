#ifndef KICKCAM_PROCESSING_STATISTICS_H
#define KICKCAM_PROCESSING_STATISTICS_H

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"

namespace kickcam::processing
{
    constexpr std::size_t ZONES = 16; // along each axis
    constexpr std::size_t BINS = 64;
    constexpr int SHADES = 6; // the Minkowski norm of shades_of_grey

    // Samples one 2x2 Bayer cell in four along each axis, other layouts one pixel in eight. Sums use sample units above
    // black.
    struct Statistics
    {
        uint32_t range{}; // white minus black, in samples
        // Row-major zones count cells and sum RGB. Exclude cells with green below 2% of the range or any sample above
        // 95%.
        std::array<std::array<uint64_t, 3>, ZONES * ZONES> sums{};
        std::array<uint64_t, ZONES * ZONES> cells{};
        // Over the same cells: the sum of (sample / range)^SHADES, and of the RGB gradient magnitude to the cells two
        // cells right and below when those are kept too.
        std::array<std::array<double, 3>, ZONES * ZONES> powers{};
        std::array<std::array<double, 3>, ZONES * ZONES> edges{};
        // Every cell or pixel sampled, by luminance in bin luminance * BINS / (range + 1): the count and the sum of
        // luminance. Luminance is (red + 2 green + blue) / 4, Y for YUV, the sample for mono. Only Bayer fills the zones.
        std::array<uint64_t, BINS> bin_cells{};
        std::array<uint64_t, BINS> bin_sums{};
        // The same bins by red, green and blue sample, filled for Bayer, RGB and BGR; zero for the other layouts.
        std::array<std::array<uint64_t, BINS>, 3> channel_cells{};
    };

    // Areas of grid x grid, each merging (ZONES / grid)^2 zones; grid divides ZONES.
    struct GreyZones
    {
        double tint{0.3};  // largest |log(red / green)| and |log(blue / green)| of a grey area
        double share{0.1}; // fewest grey areas, as a share of the areas with red and blue, to use only them
        std::size_t grid{8};
    };

    struct GreyMap
    {
        std::bitset<ZONES * ZONES> grey; // row-major zones, set for each zone of an area that looks grey
        bool enough{false};              // false: too few grey areas, grey_world uses all zones
    };

    // Adds cells or pixels with top rows in [first, last). Disjoint row partitions sum to the whole frame. Black and white use
    // Settings units. Returns not_implemented for depth and JPEG frames or out_of_range for short payloads.
    result<void> accumulate(Frame const& frame, float black, float white, uint32_t first, uint32_t last,
                            Statistics& statistics);

    // Returns RGB gains that make the zone sums grey, with green fixed at 1. Returns out_of_range without red or blue.
    result<std::array<float, 3>> grey_world(Statistics const& statistics);

    // The areas that look grey once gains apply. Returns out_of_range for a gain not above zero.
    result<GreyMap> grey_map(Statistics const& statistics, std::array<float, 3> const& gains, GreyZones const& zones = {});

    // Returns the factors, green fixed at 1, by which to multiply gains so that the areas grey_map finds become grey.
    // Without enough of them, uses all zones as grey_world(statistics) does. Returns out_of_range without red or blue,
    // or for a gain not above zero, which no factor can correct.
    result<std::array<float, 3>> grey_world(Statistics const& statistics, std::array<float, 3> const& gains,
                                            GreyZones const& zones = {});

    // Shades of grey (Finlayson and Trezzi): the SHADES-norm of each channel is grey, which weighs bright surfaces
    // most; between grey_world (norm 1) and white patch (the maximum). Returns factors as grey_world does.
    result<std::array<float, 3>> shades_of_grey(Statistics const& statistics, std::array<float, 3> const& gains);

    // Grey edge (van de Weijer, Gevers and Gijsenij): the mean gradient is grey, so large areas of one colour weigh
    // little. Returns factors as grey_world does.
    result<std::array<float, 3>> grey_edge(Statistics const& statistics, std::array<float, 3> const& gains);

    // Returns mean luminance as a fraction of the range, leaving out the brightest highlights share of the cells, or
    // out_of_range without samples.
    result<double> mean_level(Statistics const& statistics, double highlights = 0.0);

    // The luminance below which share of the samples falls, as a fraction of the range, spread evenly within its bin.
    // Returns out_of_range without samples.
    result<double> level_at(Statistics const& statistics, double share);
}

#endif
