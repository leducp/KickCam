#ifndef KICKCAM_PROCESSING_SETTINGS_H
#define KICKCAM_PROCESSING_SETTINGS_H

#include <array>
#include <cstdint>

#include "kickcam/PixelFormat.h"

namespace kickcam::processing
{
    // The transfer curve from linear values to 8-bit codes.
    enum class Curve
    {
        linear,
        srgb, // IEC 61966-2-1
    };

    // The demosaic. The colour matrix always mixes linear values, before the curve.
    // A backend may deliver proper for fast when it is no slower: VulkanDemosaic always does.
    enum class Quality
    {
        proper, // Malvar, He and Cutler's gradient-corrected linear interpolation (ICASSP 2004)
        fast,   // bilinear interpolation: faster, softer, with colour fringes on edges
    };

    constexpr float MAX_GAIN = 256.0f;
    constexpr float MAX_COEFFICIENT = 8.0f;

    constexpr std::array<float, 9> IDENTITY{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};

    struct Settings
    {
        float black{0.0f};                            // fractions of the largest sample: black maps to 0, white to 255
        float white{1.0f};
        std::array<float, 3> gains{1.0f, 1.0f, 1.0f}; // red, green, blue, from 0 to MAX_GAIN
        std::array<float, 9> matrix{IDENTITY};        // row-major on linear RGB, under MAX_COEFFICIENT in magnitude
        Curve curve{Curve::linear};
        Quality quality{Quality::proper};
        bool reverse_x{false};
        bool reverse_y{false};
        uint32_t pixel_format{pfnc::RGB8};            // the image written, as Converter lists them

        bool operator==(Settings const&) const = default;
    };
}

#endif
