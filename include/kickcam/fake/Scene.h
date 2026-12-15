#ifndef KICKCAM_FAKE_SCENE_H
#define KICKCAM_FAKE_SCENE_H

#include <cstdint>
#include <span>

#include "kickcam/processing/ColorChecker.h"

namespace kickcam::fake
{
    // The scenes of the fake camera, opened with AnyCamera::open("fake:").
    enum class Pattern
    {
        color_checker, // processing::CHECKER_SRGB patches on a dark card over a mid-grey background
        siemens_star,  // 36 dark and light spoke pairs, antialiased, over a mid-grey background
        zone_plate,    // concentric rings reaching 0.5 cycles per pixel at the edge of the inscribed circle
        color_bars,    // white, yellow, cyan, green, magenta, red, blue and black at 0.75
        gradient,      // grey rising linearly from 0 at the left edge to 1 at the right edge
    };

    // Linear RGB relative to white, 3 values per pixel, rows from the top. scene must hold width * height * 3 values.
    void render(Pattern pattern, uint32_t width, uint32_t height, std::span<float> scene);

    // Centres of dark skin, bluish green, black and white in Pattern::color_checker at this size.
    processing::Corners checker_corners(uint32_t width, uint32_t height);

    // IEC 61966-2-1 on [0, 1].
    float srgb_to_linear(float encoded);
    float linear_to_srgb(float linear);
}

#endif
