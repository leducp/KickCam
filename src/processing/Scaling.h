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

    // 8-bit codes: R'G'B', or Y'CbCr with BT.601 weights in full range (JFIF), or with BT.601 or BT.709 weights in
    // limited range.
    enum class Encoding
    {
        rgb,
        jfif,
        bt601,
        bt709,
    };

    // Three 8-bit components to three others: rows of coefficients, and the constants they add with the rounding, all
    // with 16 fraction bits. Over sums of 2^k components, a row gives their mean with its constant times 2^k and a
    // shift of 16 + k.
    struct Transform
    {
        std::array<int32_t, 9> matrix;
        std::array<int32_t, 3> offset;
    };

    Transform transform(Encoding from, Encoding to);

    enum class Output
    {
        rgb,
        bgr,
        ycbcr422, // Y0 Cb Y1 Cr
        ycbcr420, // the Y plane, then the Cb Cr pairs
    };

    struct Target
    {
        Output output;
        Encoding encoding;
    };

    // not_implemented for a pixel format the converters do not write.
    result<Target> target_of(uint32_t pixel_format);

    // The code of each value from 0 to ONE.
    std::array<uint8_t, ONE + 1> tabulate(Curve curve);
}

#endif
