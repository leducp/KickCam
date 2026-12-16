#ifndef KICKCAM_PROCESSING_SETTINGS_H
#define KICKCAM_PROCESSING_SETTINGS_H

#include <array>
#include <cstddef>
#include <cstdint>

#include "kickcam/Error.h"
#include "kickcam/PixelFormat.h"

namespace kickcam::processing
{
    enum class Curve
    {
        linear,
        srgb, // IEC 61966-2-1
    };

    // Settings::gamma is rounded to the nearest multiple of GAMMA_STEP within [GAMMA_MIN, GAMMA_MAX].
    constexpr float GAMMA_MIN = 0.5f;
    constexpr float GAMMA_MAX = 2.0f;
    constexpr float GAMMA_STEP = 0.05f;

    // Bayer interpolation. On Vulkan, bilinear runs Malvar-He-Cutler: same cost, better quality. Vulkan returns
    // not_implemented for gbtf on a device without fp16 arithmetic (shaderFloat16) or relative subgroup shuffles, for
    // gbtf with a median filter and mlri on a device with less than 256 invocations per workgroup, for gbtf with a
    // median filter on less than 14 KB of shared memory, and for mlri on less than 26 KB. Full references:
    // docs/guide/processing.md.
    //
    // directional and malvar_quad convert straight to YCbCr601_422_8, in one pass of 16-bit floats, on Vulkan only:
    // the CPU returns not_implemented. Vulkan also returns not_implemented for them without buffer device addresses,
    // 16-bit float arithmetic, 16 and 64-bit integers, and subgroups of 32 (required through
    // VK_EXT_subgroup_size_control on a device that varies them), and on other settings than: BayerRG12p or BayerBG12p
    // input with rows a multiple of 4 bytes apart, width a multiple of 8, even height, the sRGB curve with gamma 1, no
    // reverse_x or reverse_y, no false colour filter, and in a dma-buf an offset and pitch multiple of 16. They return
    // out_of_range for a gain above a quarter of white - black in samples, malvar_quad also for a gain below 2^-32 of it,
    // such as 0.
    enum class Interpolation
    {
        bilinear, // softens edges and produces colour fringes
        malvar,   // Malvar, He and Cutler's gradient-corrected linear interpolation (ICASSP 2004)
        // Gradient based threshold free green: colour differences estimated from the four sides, weighted by their
        // gradients instead of a hard direction choice. Red and blue by colour differences. gbtf and mlri interpolate
        // sRGB-encoded samples, decoded to linear values before the matrix.
        // Green: Pekkucuksen and Altunbasak, ICIP 2010.
        // Red and blue: Hamilton and Adams, Eastman Kodak, US 5,629,734, 1997.
        gbtf,
        // GBTF green, then red and blue by minimized-Laplacian residual interpolation: in every 5 x 5 window red or
        // blue is fitted as a linear function of green, and only the residuals of the fits are interpolated. About half
        // the colour error of gbtf on saturated colour edges, where green changes across them, at several times its
        // cost.
        // Kiku, Monno, Tanaka and Okutomi, minimized-Laplacian residual interpolation, SPIE 9023, 2014.
        // Kiku, Monno, Tanaka and Okutomi, weighted mean of the fits, IEEE TIP 25(3), 2016.
        mlri,
        // Green from the horizontal and vertical colour difference estimates, each smoothed [1 2 1] along its direction
        // and weighted by the other direction's squared gradient, then clamped to the four greens around. Red and blue
        // by colour differences. Cb and Cr are those of each 2 x 2 quad, filtered along the row by a median of 3 and
        // [1 2 1]. Quality and time against the others: docs/guide/processing.md.
        // Green: Hamilton and Adams, Eastman Kodak, US 5,629,734, 1997, weighted as Pekkucuksen and Altunbasak, ICIP
        // 2010.
        directional,
        // Malvar, He and Cutler's green, clamped to the four greens around. Red and blue only per 2 x 2 quad, as the
        // quad's mean green and bilinear colour differences; each pixel's luma is the curve of its green offset by the
        // quad's, and Cb and Cr those of the quad filtered [1 2 1] along the row. Faster than directional, with
        // more false colour.
        malvar_quad,
    };

    constexpr uint8_t MAX_MEDIAN_PASSES = 3;

    // A filter on R-G and B-G after Bayer interpolation, before the matrix and curve: on linear values, sRGB-encoded
    // ones after gbtf and mlri.
    enum class FalseColour
    {
        none,
        // Each pass replaces R-G and B-G by their median over 3 x 3 pixels. It removes zipper and false colour at sharp
        // edges and also coloured detail narrower than about two pixels.
        // Freeman, Polaroid, US 4,663,655, 1987, and its division US 4,724,395, 1988; also dcraw's median filter.
        median,
        // Guided filter with green as the guide: in every window (5 x 5, or as Detail::guided_window sets) R-G and B-G
        // are fitted as a linear function of green, and each pixel takes the mean of its windows' fits weighted by
        // 1 / (var(R-G or B-G) + eps), which favours the windows that no colour edge crosses. It removes the colour that
        // follows green's edges, which is what interpolation leaves, and about half of the chroma noise, and keeps
        // colour edges. Uniform areas keep their exact colour.
        // He, Sun and Tang, guided image filtering, ECCV 2010. The 1 / (var + eps) weighting is KickCam's own: theirs
        // is uniform.
        guided,
        // Not a filter on R-G and B-G: 4:2:2 output takes Cb and Cr per 2 x 2 quad, filtered along the row by a median
        // of 3 then [1 2 1], as directional does. Much cheaper than guided, with more false colour left. Other
        // interpolations than gbtf and other outputs return not_implemented. Vulkan also returns not_implemented for it
        // on an odd height.
        quad,
    };

    // The guided filter's windows.
    enum class GuidedWindow
    {
        five,  // 5 x 5
        // 3 x 3: 10 to 17% less GPU time for the filter; more false colour and chroma noise left than with 5 x 5, less
        // than one median pass leaves.
        three,
    };

    // What a conversion trades between detail and time.
    struct Detail
    {
        Interpolation interpolation{Interpolation::malvar};
        FalseColour false_colour{FalseColour::none};
        uint8_t median_passes{1}; // 1 to MAX_MEDIAN_PASSES, with FalseColour::median only
        GuidedWindow guided_window{GuidedWindow::five}; // with FalseColour::guided only
        // JPEG: libjpeg-turbo's fast inverse DCT. It reaches only the blocks a scaled decode still decodes at 8 x 8,
        // such as 4:2:0 chroma at half scale.
        bool fast_idct{false};

        bool operator==(Detail const&) const = default;
    };

    // Presets of Detail: an interpolation each, no false colour filter, which the caller adds.
    enum class Quality
    {
        fast,     // bilinear, fast IDCT
        balanced, // Malvar-He-Cutler: Detail's defaults
        high,     // GBTF
    };

    Detail detail_of(Quality quality);

    // JPEG output is ceil(width / scale) x ceil(height / scale), from libjpeg-turbo's scaled inverse DCT. Other inputs
    // take one only.
    enum class Scale
    {
        one = 1,
        half = 2,
        quarter = 4,
        eighth = 8,
    };

    constexpr float MAX_GAIN = 256.0f;
    constexpr float MAX_COEFFICIENT = 8.0f;

    constexpr std::array<float, 9> IDENTITY{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};

    struct Settings
    {
        float black{0.0f};                            // fractions of the largest sample: black maps to 0, white to 255
        float white{1.0f};
        std::array<float, 3> black_offsets{}; // added to black for red, green and blue samples, which keep black's range
        std::array<float, 3> gains{1.0f, 1.0f, 1.0f}; // red, green, blue, from 0 to MAX_GAIN
        std::array<float, 9> matrix{IDENTITY};        // row-major on linear RGB, under MAX_COEFFICIENT in magnitude
        Curve curve{Curve::linear};
        float gamma{1.0f}; // before the curve, linear values are raised to 1 / gamma: above 1 brightens the mid-tones
        Detail detail{};
        bool reverse_x{false};
        bool reverse_y{false};
        Scale scale{Scale::one};
        uint32_t pixel_format{pfnc::RGB8};

        bool operator==(Settings const&) const = default;
    };

    // Demosaic and VulkanDemosaic produce the same 8-bit output, but for Interpolation::gbtf, which Vulkan computes in
    // fp16: there the two are statistically equivalent, with the same CPSNR within 0.01 dB, most bytes equal and a few
    // pixels apart.
    //
    // Both accept all Bayer depths in format_of, RGB8, BGR8
    // and BT.601 YUV 4:2:2 in either byte order and range. RGB pixels use the Bayer colour settings without
    // interpolation. YUV and JPEG ignore black, black offsets, white, gains, matrix, gamma and curve. JPEG requires Demosaic with
    // libjpeg-turbo, otherwise conversion returns not_implemented.
    //
    // Interpolation and false colour filters apply to Bayer input only, fast_idct to JPEG only.
    //
    // Settings::pixel_format selects the output. reverse_x and reverse_y mirror it. Rows have no padding except
    // in a dma-buf, which VulkanDemosaic writes at its pitch.
    //
    // RGB8 and BGR8 use 3 bytes per pixel. YCbCr422_8, YCbCr601_422_8 and YCbCr709_422_8 store Y0 Cb Y1 Cr in 2 bytes
    // per pixel and require even width.
    //
    // YCbCr420_8_YY_CbCr_Semiplanar, YCbCr601_420_8_YY_CbCr_Semiplanar and YCbCr709_420_8_YY_CbCr_Semiplanar use NV12
    // (1.5 bytes per pixel). Both dimensions must be even. A width x height Y plane precedes width/2 x height/2 Cb Cr
    // pairs.
    //
    // Plain YCbCr uses full-range JFIF (BT.601, 0..255). The 601 and 709 variants use BT.601 and BT.709 weights with
    // luma 16..235 and chroma 16..240. Chroma averages the two or four pixels sharing it. Conversion uses R'G'B' codes
    // after colour settings, also for YUV input. JPEG supplies Y'CbCr directly.
    //
    // A conversion writes image_bytes of the scaled dimensions. It returns not_implemented for unsupported inputs,
    // outputs or scales (a scale other than one needs JPEG), and out_of_range for short input or output, invalid output
    // dimensions, odd output width except for JPEG to RGB8/BGR8, median passes outside 1 to MAX_MEDIAN_PASSES with
    // FalseColour::median, a gamma outside [GAMMA_MIN, GAMMA_MAX], or a black offset below zero or putting black at or
    // past white. Bayer frames must be at least 4 pixels wide and 3 high, within the backend's size limit.

    // Returns the output size in bytes, not_implemented for an unsupported format or out_of_range for invalid
    // dimensions.
    result<std::size_t> image_bytes(uint32_t pixel_format, uint32_t width, uint32_t height);

    // ceil(length / scale): an output width or height of a JPEG frame decoded at that scale.
    uint32_t scaled(uint32_t length, Scale scale);
}

#endif
