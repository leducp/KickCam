#ifndef KICKCAM_TOOLS_VIEWER_PIXELS_H
#define KICKCAM_TOOLS_VIEWER_PIXELS_H

#include <cstdint>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/processing/Format.h"

namespace kickcam::viewer
{
    // YUV and JPEG samples are already encoded for the screen; the others are linear.
    bool gamma_encoded(processing::Layout layout);

    // Returns the mean luminance as a fraction of full scale, leaving out the brightest highlights share. Bayer frames
    // use processing::Statistics. Other frames sample every eighth pixel along each axis, counting the centre third
    // twice. Returns image_format errors or not_implemented for depth and JPEG.
    result<double> mean_level(Frame const& frame, double highlights);

    // Returns one 16-bit word per mono or Bayer sample without padding.
    void widen(Frame const& frame, processing::Format format, std::vector<uint16_t>& samples);

    struct Region
    {
        uint32_t x;
        uint32_t y;
        uint32_t width;
        uint32_t height;
    };

    // Clips the region to the image and aligns it to even Bayer coordinates and whole packing groups. Returns
    // image_format errors, not_implemented for JPEG or out_of_range if alignment leaves the region empty.
    result<Frame> crop(Frame const& frame, Region region);

    // Clamps t to [0, 1]. Near to far runs from dark blue through cyan, green and yellow to dark red.
    std::array<uint8_t, 3> depth_colour(double t);
}

#endif
