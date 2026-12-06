#ifndef KICKCAM_PROCESSING_CONVERTER_H
#define KICKCAM_PROCESSING_CONVERTER_H

#include <cstdint>
#include <span>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/processing/Settings.h"

namespace kickcam::processing
{
    // Converts whole Bayer frames to 8-bit colour as Settings describes. Backends differ in where the work runs, not in
    // the result.
    class Converter
    {
    public:
        virtual ~Converter() = default;

        // Writes `out`, an image of the frame's size with 3 bytes per pixel and no padding. not_implemented for a frame
        // that is not Bayer; out_of_range for one whose payload does not hold the image, whose width is odd or under 4,
        // whose height is under 3, that exceeds the backend's maximum size, or for a smaller `out`.
        virtual result<void> convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out) = 0;
    };
}

#endif
