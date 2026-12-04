#ifndef KICKCAM_TOOLS_VIEWER_PIXELS_H
#define KICKCAM_TOOLS_VIEWER_PIXELS_H

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kickcam/Frame.h"

namespace kickcam::viewer
{
    enum class Layout
    {
        mono,
        bayer,
        rgb,
        bgr,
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

    // Mono 8, 10, 12 and 16 bits, RGB8, BGR8, and the four Bayer patterns in 8, 10, 12 and 16 bits and 12Packed. Empty
    // for another pixel format.
    std::optional<Format> format_of(uint32_t pixel_format);

    // Bytes of one line of the image, without its padding.
    std::size_t line_bytes(Format format, uint32_t width);

    // The frame's format, when format_of knows it and the payload holds the whole image.
    std::optional<Format> image_format(Frame const& frame);

    // Unpacks a 12Packed frame into width * height samples, line after line.
    void unpack12(Frame const& frame, std::vector<uint16_t>& samples);

    // Mean sample value, as a fraction of the largest, from one sample in seven along each axis. Empty for a frame
    // image_format refuses.
    std::optional<double> mean_level(Frame const& frame);

    // A rectangle of the image, in pixels.
    struct Region
    {
        uint32_t x;
        uint32_t y;
        uint32_t width;
        uint32_t height;
    };

    // Mean red, green and blue of the 2x2 Bayer cells inside the region, clipped to the image, as fractions of the
    // largest sample. Empty for another layout, or a region holding no cell.
    std::optional<std::array<double, 3>> channel_means(Frame const& frame, Region region);
}

namespace kickcam::viewer
{
    // A feature entry's name with spaces where words and numbers meet: BayerRG12Packed reads Bayer RG 12 Packed.
    std::string spaced(std::string_view name);
}

#endif
