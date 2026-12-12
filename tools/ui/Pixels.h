#ifndef KICKCAM_TOOLS_UI_PIXELS_H
#define KICKCAM_TOOLS_UI_PIXELS_H

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/processing/Format.h"

namespace kickcam::ui
{
    // YUV and JPEG samples are already encoded for the screen; the others are linear.
    bool gamma_encoded(processing::Layout layout);

    // Returns the mean luminance of processing::accumulate as a fraction of full scale, leaving out the brightest
    // highlights share. Frames other than Bayer count the centre third twice. Returns image_format errors or
    // not_implemented for depth and JPEG.
    result<double> mean_level(Frame const& frame, double highlights);

    // The level an exposure step toward target should see: mean_level, raised so that the step leaves the brightest
    // 0.5% of the samples at or below 95% of full scale.
    result<double> exposure_level(Frame const& frame, double highlights, double target);

    // Returns one 16-bit word per mono or Bayer sample without padding.
    void widen(Frame const& frame, processing::Format format, std::vector<uint16_t>& samples);

    // The samples at a pixel, as "raw 87 (G)" for Bayer or "R 12  G 34  B 56": empty for JPEG, a pixel outside the frame
    // or a short payload. Scratch holds the line's samples up to the pixel.
    std::string describe_pixel(Frame const& frame, uint32_t x, uint32_t y, std::vector<uint16_t>& scratch);

    // Clamps t to [0, 1]. Near to far runs from dark blue through cyan, green and yellow to dark red.
    std::array<uint8_t, 3> depth_colour(double t);
}

#endif
