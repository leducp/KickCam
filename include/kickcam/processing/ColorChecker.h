#ifndef KICKCAM_PROCESSING_COLORCHECKER_H
#define KICKCAM_PROCESSING_COLORCHECKER_H

#include <array>
#include <cstddef>
#include <cstdint>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/processing/Settings.h"

namespace kickcam::processing
{
    // The 24-patch ColorChecker, upright: 6 columns by 4 rows, from dark skin at the top left to black at the bottom
    // right, white at the bottom left.
    constexpr std::size_t PATCHES = 24;
    constexpr uint8_t CLIPPED = 250; // a code at or past it may hide a clipped channel

    // The chart maker's sRGB codes, row by row.
    constexpr std::array<std::array<uint8_t, 3>, PATCHES> CHECKER_SRGB{{
        {115, 82, 68}, {194, 150, 130}, {98, 122, 157}, {87, 108, 67}, {133, 128, 177}, {103, 189, 170},
        {214, 126, 44}, {80, 91, 166}, {193, 90, 99}, {94, 60, 108}, {157, 188, 64}, {224, 163, 46},
        {56, 61, 150}, {70, 148, 73}, {175, 54, 60}, {231, 199, 31}, {187, 86, 149}, {8, 133, 161},
        {243, 243, 242}, {200, 200, 200}, {160, 160, 160}, {122, 122, 121}, {85, 85, 85}, {52, 52, 52},
    }};

    struct Point
    {
        double x; // pixels
        double y;
    };

    // Centres of dark skin, bluish green, black and white.
    using Corners = std::array<Point, 4>;

    // Each patch averages a box of half a pitch around its centre.
    struct Patches
    {
        std::array<std::array<uint64_t, 3>, PATCHES> sums{}; // RGB codes
        std::array<uint64_t, PATCHES> pixels{};
        std::array<bool, PATCHES> clipped{};                 // a code at or past CLIPPED in any frame
    };

    // Row by row from dark skin, interpolated between the corners.
    std::array<Point, PATCHES> patch_centres(Corners const& corners);

    // Finds the patches as the largest cluster of uniform squares of one size, on a 6 x 4 lattice tilted well under 45
    // degrees from the image axes, the white patch the brightest corner. Returns not_implemented unless RGB8 or BGR8,
    // not_available without such a lattice, out_of_range when its corner patches reach off the frame.
    result<Corners> find_corners(Frame const& frame);

    // Adds the frame's patches. Repeat over frames developed with the same settings to average their noise. Returns
    // not_implemented unless RGB8 or BGR8, out_of_range for a short payload or a patch off the frame.
    result<void> measure(Frame const& frame, Corners const& corners, Patches& patches);

    struct DeltaE
    {
        double mean; // CIE76 over the patches used
        double max;
    };

    struct ColorFit
    {
        std::array<float, 3> gains;  // the settings' gains corrected by the grey row, green unchanged
        std::array<float, 9> matrix; // for Settings::matrix, each row summing to one
        std::array<bool, PATCHES> used;
        DeltaE before;               // balanced, without the matrix
        DeltaE after;
    };

    // Fits patches measured from frames developed with settings, which must have the identity matrix. The fit leaves
    // out clipped and black patches. Returns invalid_parameter for another matrix, not_available with fewer than two
    // greys or twelve patches usable, out_of_range for a gain or coefficient past the Settings bounds.
    result<ColorFit> fit(Patches const& patches, Settings const& settings);
}

#endif
