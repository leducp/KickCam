#ifndef KICKCAM_PROCESSING_SCALING_H
#define KICKCAM_PROCESSING_SCALING_H

#include <array>
#include <cstddef>
#include <cstdint>

#include "kickcam/processing/Format.h"
#include "kickcam/processing/Settings.h"

namespace kickcam::processing
{
    // ONE maps to output 255. Four fractional bits preserve sRGB shadow detail where a code spans 1/3300 of full scale.
    constexpr int ONE = 4080;

    struct Scaling
    {
        std::array<int, 3> black; // in samples, for red, green and blue samples
        int white;
        uint32_t up;   // the CPU bilinear interpolation's index of a sample: the sample times up, or with down times down / 65536
        uint32_t down;
        int right;     // the bits an index drops from a sample
        std::array<float, 3> factors;  // linear values per sample above black, ONE being white
        std::array<int16_t, 9> matrix; // with 12 fraction bits
    };

    Scaling scaling_of(Settings const& settings, Depth depth);

    using Matrix = std::array<double, 9>; // row-major 3x3

    Matrix inverse(Matrix const& m);

    // not_implemented for a value outside Scale, or for a scale other than one on input other than JPEG.
    result<void> check_scale(Scale scale, Layout layout);

    // Y'CbCr uses full-range BT.601 (JFIF), limited-range BT.601 or limited-range BT.709.
    enum class Encoding
    {
        rgb,
        jfif,
        bt601,
        bt709,
    };

    // Coefficients and rounding offsets have 16 fractional bits. For a sum of 2^k pixels, scale the offset by 2^k and
    // shift by 16 + k to get the mean.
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

    constexpr std::size_t GAMMAS = 31; // GAMMA_MIN to GAMMA_MAX by GAMMA_STEP

    // The nearest gamma of the grid: 10 for 1.
    std::size_t gamma_index(float gamma);

    // True when the curve leaves values as they are: linear, with a gamma of 1.
    bool plain(Settings const& settings);

    std::array<uint8_t, ONE + 1> tabulate(Curve curve, std::size_t gamma);

    // gbtf and mlri interpolate sRGB-encoded values from 0 to ONE: linear values to encoded ones, and back.
    struct SrgbTables
    {
        std::array<uint16_t, ONE + 1> encode;
        std::array<uint16_t, ONE + 1> decode;
    };

    SrgbTables const& srgb_tables();

    // Whether the interpolation works on sRGB-encoded values.
    bool encoded(Interpolation interpolation);

    struct Admission
    {
        Format format;
        Target target;
        uint32_t width; // of the output
        uint32_t height;
        std::size_t bytes;
    };

    // Checks the frame format, the output pixel format, the scale and the output dimensions, in that order.
    result<Admission> admit(Frame const& frame, Settings const& settings);

    // As above, for a frame of that format and size with a whole payload.
    result<Admission> admit(uint32_t pixel_format, uint32_t width, uint32_t height, Settings const& settings);
}

#endif
