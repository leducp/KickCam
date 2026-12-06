#ifndef KICKCAM_TOOLS_VIEWER_PIXELS_H
#define KICKCAM_TOOLS_VIEWER_PIXELS_H

#include <array>
#include <cstdint>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"

namespace kickcam::viewer
{
    enum class Layout
    {
        mono,
        bayer,
        rgb,
        bgr,
        yuyv,  // Y0 U Y1 V: two pixels share their chroma
        uyvy,  // U Y0 V Y1
        depth, // distances, 0 where the camera measured none
        jpeg,  // a compressed image, of any size up to the payload
    };

    // Above 8 bits, samples sit in the low bits of a little-endian 16-bit word, except packed12.
    enum class Depth
    {
        bits8,
        bits10,
        bits12,
        bits16,
        packed12, // GigE Vision's legacy Packed: two pixels in three bytes
    };

    // The largest sample value.
    double full_scale(Depth depth);

    struct Format
    {
        Layout layout;
        Depth depth;
        int red_x; // a Bayer layout's red position in the 2x2 cell
        int red_y;
    };

    // Mono 8, 10, 12 and 16 bits, RGB8, BGR8, the four Bayer patterns in 8, 10, 12 and 16 bits and 12Packed, YUV 4:2:2
    // as YUYV and UYVY, 16-bit depth (Coord3D_C16) and JPEG. not_implemented for another pixel format.
    result<Format> format_of(uint32_t pixel_format);

    // YUV and JPEG samples are already encoded for the screen; the others are linear.
    bool gamma_encoded(Layout layout);

    // Bytes of one line of the image, without its padding.
    std::size_t line_bytes(Format format, uint32_t width);

    // The frame's format, when format_of knows it; out_of_range when the dimensions are 0 or the payload does not hold
    // the whole image, or is empty for JPEG.
    result<Format> image_format(Frame const& frame);

    // Unpacks a 12Packed frame into width * height samples, line after line.
    void unpack12(Frame const& frame, std::vector<uint16_t>& samples);

    // Mean sample value, as a fraction of the largest, from one sample in seven along each axis; luma only for YUV.
    // Fails as image_format does, and with not_implemented for depth and JPEG.
    result<double> mean_level(Frame const& frame);

    // A rectangle of the image, in pixels.
    struct Region
    {
        uint32_t x;
        uint32_t y;
        uint32_t width;
        uint32_t height;
    };

    // Mean red, green and blue of the 2x2 Bayer cells inside the region, clipped to the image, as fractions of the
    // largest sample. Fails as image_format does, with not_implemented for another layout, and with out_of_range for a
    // region holding no cell.
    result<std::array<double, 3>> channel_means(Frame const& frame, Region region);

    // Depth colours from near (t = 0, dark blue) to far (t = 1, dark red), through cyan, green and yellow. t is clamped
    // to [0, 1].
    std::array<uint8_t, 3> depth_colour(double t);
}

#endif
