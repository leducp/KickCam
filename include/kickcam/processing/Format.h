#ifndef KICKCAM_PROCESSING_FORMAT_H
#define KICKCAM_PROCESSING_FORMAT_H

#include <cstddef>
#include <cstdint>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"

namespace kickcam::processing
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
    uint32_t full_scale(Depth depth);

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

    // Bytes of one line of the image, without its padding.
    std::size_t line_bytes(Format format, uint32_t width);

    // The frame's format, when format_of knows it; out_of_range when the dimensions are 0 or the payload does not hold
    // the whole image, or is empty for JPEG.
    result<Format> image_format(Frame const& frame);

    // Decodes the first count samples of a line, three per pixel in RGB and two in YUV, dropping the bits above the depth.
    void unpack(Depth depth, uint8_t const* line, std::size_t count, uint16_t* samples);
}

#endif
