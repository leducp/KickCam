#ifndef KICKCAM_PROCESSING_CONVERTER_H
#define KICKCAM_PROCESSING_CONVERTER_H

#include <cstdint>
#include <span>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/processing/Settings.h"

namespace kickcam::processing
{
    // Converts whole frames to 8-bit colour as Settings describes. Backends differ in where the work runs, not in the
    // result. What each converts:
    // - Bayer of every depth format_of knows: Demosaic and VulkanDemosaic.
    // - YUV 4:2:2, both byte orders and both ranges: Demosaic only, VulkanDemosaic returns not_implemented. The camera
    //   already applied its colour settings: black, white, gains, matrix and curve are ignored.
    // Both write RGB8 or BGR8 as Settings::pixel_format asks, mirrored as reverse_x and reverse_y ask.
    class Converter
    {
    public:
        virtual ~Converter() = default;

        // Writes `out`, an image of the frame's size with 3 bytes per pixel and no padding. not_implemented for a frame
        // the backend does not convert; out_of_range for one whose payload does not hold the image, whose width is odd,
        // or for a smaller `out`, and for Bayer one whose width is under 4, whose height is under 3 or that exceeds the
        // backend's maximum size.
        virtual result<void> convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out) = 0;
    };
}

#endif
