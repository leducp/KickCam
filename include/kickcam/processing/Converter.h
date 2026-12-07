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
    // Converts whole frames to 8-bit images as Settings describes. Backends differ in where the work runs, not in the
    // result. What each converts:
    // - Bayer of every depth format_of knows: Demosaic and VulkanDemosaic.
    // - RGB8 and BGR8: Demosaic and VulkanDemosaic. Each pixel takes black, white, gains, matrix and curve as a flat
    //   area of its colour does in Bayer; there is nothing to interpolate, so the quality does not apply.
    // - YUV 4:2:2, both byte orders, BT.601 in both ranges: Demosaic and VulkanDemosaic. The camera already applied its
    //   colour settings: black, white, gains, matrix and curve are ignored.
    // - JPEG: Demosaic only, built with libjpeg-turbo, else not_implemented. Its colour settings are ignored too.
    //
    // Settings::pixel_format selects the image written, mirrored as reverse_x and reverse_y ask, without padding:
    // - RGB8, BGR8: 3 bytes per pixel.
    // - YCbCr422_8, YCbCr601_422_8, YCbCr709_422_8: Y0 Cb Y1 Cr, 2 bytes per pixel; the width must be even.
    // - YCbCr420_8_YY_CbCr_Semiplanar, YCbCr601_420_8_YY_CbCr_Semiplanar, YCbCr709_420_8_YY_CbCr_Semiplanar (NV12): the
    //   Y plane, width x height bytes, then width / 2 x height / 2 Cb Cr pairs, 1.5 bytes per pixel; the width and the
    //   height must be even.
    // YCbCr is JFIF: BT.601 weights over the full range 0..255. 601 and 709 are BT.601 and BT.709 weights in limited
    // range, luma 16..235 and chroma 16..240. Chroma is the mean of the 2 or 2x2 pixels sharing it. Y'CbCr comes from
    // the R'G'B' codes the colour settings give; a YUV input goes through R'G'B' too, a JPEG does not.
    class Converter
    {
    public:
        virtual ~Converter() = default;

        // Writes `out`, at least image_bytes long. not_implemented for a frame or a pixel format the backend does not
        // convert; out_of_range for a frame whose payload does not hold the image, for a size the output layout cannot
        // hold or a smaller `out`, for an odd width except from JPEG to RGB8 or BGR8, and for Bayer one whose width is
        // under 4, whose height is under 3 or that exceeds the backend's maximum size.
        virtual result<void> convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out) = 0;
    };

    // The bytes of an image the converters write. not_implemented for a pixel format they do not write; out_of_range
    // for a size it cannot hold.
    result<std::size_t> image_bytes(uint32_t pixel_format, uint32_t width, uint32_t height);
}

#endif
