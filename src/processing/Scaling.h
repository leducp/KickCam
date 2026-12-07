#ifndef KICKCAM_PROCESSING_SCALING_H
#define KICKCAM_PROCESSING_SCALING_H

#include <array>
#include <cstdint>

#include "kickcam/processing/Format.h"
#include "kickcam/processing/Settings.h"

namespace kickcam::processing
{
    // Samples are scaled to 0..ONE, ONE being 255 out. Its 4 fraction bits keep the sRGB curve from banding in the
    // shadows, where one 8-bit code spans 1/3300 of the range.
    constexpr int ONE = 4080;

    // The settings in the integers and factors both backends compute with, for samples of one depth.
    struct Scaling
    {
        int black; // in samples
        int white;
        uint32_t up;   // the CPU fast quality's index of a sample: the sample times up, or with down times down / 65536
        uint32_t down;
        int right;     // the bits an index drops from a sample
        std::array<float, 3> factors;  // linear values per sample above black, ONE being white
        std::array<int16_t, 9> matrix; // with 12 fraction bits
    };

    Scaling scaling_of(Settings const& settings, Depth depth);

    // The code of each value from 0 to ONE.
    std::array<uint8_t, ONE + 1> tabulate(Curve curve);
}

#endif
