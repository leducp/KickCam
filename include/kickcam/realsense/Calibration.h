#ifndef KICKCAM_REALSENSE_CALIBRATION_H
#define KICKCAM_REALSENSE_CALIBRATION_H

#include <array>
#include <cstdint>
#include <string>
#include <vector>


namespace kickcam::realsense
{
    struct Intrinsics
    {
        uint32_t width;
        uint32_t height;
        float fx;
        float fy;
        float ppx;
        float ppy;
        std::array<float, 5> distortion; // k1 k2 p1 p2 k3. Zero for rectified depth and infrared.
                                         // Colour uses inverse Brown-Conrady coefficients to undistort.
    };

    struct Extrinsics
    {
        std::array<float, 9> rotation;    // row-major
        std::array<float, 3> translation; // metres
    };

    struct Calibration
    {
        float depth_units;             // metres per Z16 count
        float baseline;                // metres, left to right imager
        std::vector<Intrinsics> depth; // one per rectified resolution, which the left infrared imager shares
        std::vector<Intrinsics> color; // one per frame size of the colour source, read through it
        Extrinsics depth_to_color;     // as librealsense reports it
        std::string firmware;          // dotted firmware version, e.g. 5.17.0.10
    };
}

#endif
