#ifndef KICKCAM_PROCESSING_CONVERTER_H
#define KICKCAM_PROCESSING_CONVERTER_H

#include <cstddef>
#include <cstdint>
#include <span>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/processing/Settings.h"

namespace kickcam::processing
{
    // Both backends produce the same 8-bit output. Both accept all Bayer depths in format_of, RGB8, BGR8 and BT.601 YUV
    // 4:2:2 in either byte order and range. RGB pixels use the Bayer colour settings without interpolation. YUV and
    // JPEG ignore black, white, gains, matrix and curve. JPEG requires Demosaic with libjpeg-turbo, otherwise
    // conversion returns not_implemented.
    //
    // Settings::pixel_format selects the output. reverse_x and reverse_y mirror it. Rows have no padding.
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
    class Converter
    {
    public:
        virtual ~Converter() = default;

        // Writes image_bytes of the scaled dimensions to out. Returns not_implemented for unsupported inputs, outputs
        // or scales (a scale other than one needs JPEG). Returns out_of_range for short input or output, invalid output
        // dimensions, or odd output width except for JPEG to RGB8/BGR8. Bayer frames must be at least 4 pixels wide and
        // 3 high, within the backend's size limit.
        virtual result<void> convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out) = 0;
    };

    // Returns the output size in bytes, not_implemented for an unsupported format or out_of_range for invalid
    // dimensions.
    result<std::size_t> image_bytes(uint32_t pixel_format, uint32_t width, uint32_t height);

    // ceil(length / scale): an output width or height of a JPEG frame decoded at that scale.
    uint32_t scaled(uint32_t length, Scale scale);
}

#endif
