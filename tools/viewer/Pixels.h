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

    // Mean sample value, as a fraction of the largest, from one sample in seven along each axis; luma only for YUV.
    // Fails as processing::image_format does, and with not_implemented for depth and JPEG.
    result<double> mean_level(Frame const& frame);

    // The samples of a mono or Bayer frame of that format, one 16-bit word each, without line padding.
    void widen(Frame const& frame, processing::Format format, std::vector<uint16_t>& samples);

    // A rectangle of the image, in pixels.
    struct Region
    {
        uint32_t x;
        uint32_t y;
        uint32_t width;
        uint32_t height;
    };

    // The frame's pixels inside the region, clipped to the image, from even coordinates so a Bayer frame keeps its
    // pattern, in whole groups of a packed depth (processing::alignment). Fails as processing::image_format does, with
    // not_implemented for JPEG, and with out_of_range for a region empty once aligned.
    result<Frame> crop(Frame const& frame, Region region);

    // Depth colours from near (t = 0, dark blue) to far (t = 1, dark red), through cyan, green and yellow. t is clamped
    // to [0, 1].
    std::array<uint8_t, 3> depth_colour(double t);
}

#endif
