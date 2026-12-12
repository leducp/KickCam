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
    constexpr uint8_t CRUSHED = 1;   // a code at or below it may hide a channel the camera crushed to black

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
        std::array<bool, PATCHES> clipped{};                 // a code at or past CLIPPED, or at or below CRUSHED, in any frame
    };

    // Row by row from dark skin, interpolated between the corners.
    std::array<Point, PATCHES> patch_centres(Corners const& corners);

    // Requires RGB8 or BGR8 and a 6 x 4 grid close to the image axes with white as its brightest corner.
    // Returns not_implemented for other formats, out_of_range for a short payload, not_available for a missing grid or
    // out_of_range at a clipped edge.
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
        std::array<float, 3> gains;         // the settings' gains corrected by the grey row, green unchanged
        std::array<float, 9> matrix;        // for Settings::matrix, each row summing to one
        std::array<float, 3> black_offsets; // the settings' black offsets plus the grey row's offset per colour
        std::array<bool, PATCHES> used;
        DeltaE before;                      // balanced, with the settings' black offsets and without the matrix
        DeltaE after;                       // with the gains, black offsets and matrix
    };

    // Use the settings that produced the frames. A nonidentity matrix or a gamma other than 1 returns invalid_parameter.
    // Needs twelve usable patches including two greys (not_available otherwise). Excludes patches with clipped or
    // crushed samples or a zero channel mean. With three greys or more, the line through the greys gives each colour's
    // offset at black, which the black offsets remove before the matrix: an offset the camera adds, such as glare or a
    // contrast stage, would otherwise tint the darks. A gain, offset or coefficient outside the Settings bounds gives
    // out_of_range.
    result<ColorFit> fit(Patches const& patches, Settings const& settings);
}

#endif
