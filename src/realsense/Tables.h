#ifndef KICKCAM_REALSENSE_TABLES_H
#define KICKCAM_REALSENSE_TABLES_H

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/realsense/Calibration.h"

// What the hardware monitor answers. Tables fail with Errc::protocol_error when short, of another type, when their CRC
// does not match, or when a value they need is zero or not finite.
namespace kickcam::realsense
{
    // The coefficients table (GETINTCAL 25).
    struct DepthTable
    {
        float baseline;                // mm, as stored: negative on the D455
        std::vector<Intrinsics> modes; // the filled entries, then 256x144 and 848x100, which derive from them
    };

    result<DepthTable> parse_depth(std::span<uint8_t const> table);

    // The colour calibration table (GETINTCAL 32).
    struct ColorTable
    {
        std::array<float, 9> intrinsic; // normalised, row-major
        std::array<float, 5> distortion;
        uint32_t width;                 // calibration size
        uint32_t height;
        Extrinsics depth_to_color;
    };

    result<ColorTable> parse_color(std::span<uint8_t const> table);

    // A mode with another aspect ratio than the calibration size is a crop of it: pixels stay square.
    Intrinsics color_intrinsics(ColorTable const& table, uint32_t width, uint32_t height);

    // "major.minor.patch.build" from a GVD reply.
    result<std::string> firmware_of(std::span<uint8_t const> gvd);

    // Whether advanced mode is on, from a UAMG reply.
    result<bool> advanced_mode(std::span<uint8_t const> uamg);

    // Metres per Z16 count outside advanced mode, on the D455.
    constexpr float DEPTH_UNITS = 0.001f;

    // Metres per Z16 count from the depth table (GET_ADV 9); fails with Errc::protocol_error for zero.
    result<float> depth_units(std::span<uint8_t const> depth_table);
}

#endif
