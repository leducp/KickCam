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

    // Above 8 bits, samples sit in the low bits of a little-endian 16-bit word, except the packed depths.
    enum class Depth
    {
        bits8,
        bits10,
        bits12,
        bits16,
        packed12,  // GigE Vision's legacy Packed: two pixels in three bytes
        packed10p, // PFNC lsb packed: a little-endian bit stream, 4 samples in 5 bytes
        packed12p, // 2 samples in 3 bytes
        packed14p, // 4 samples in 7 bytes
    };

    uint32_t full_scale(Depth depth);

    // Packed widths and crop origins must be multiples of this group size. Other depths have alignment 1.
    uint32_t alignment(Depth depth);

    struct Format
    {
        Layout layout;
        Depth depth;
        int red_x; // a Bayer layout's red position in the 2x2 cell
        int red_y;
        bool full_range{false}; // YUV: 0..255 for Y, Cb and Cr (JFIF), else 16..235 and 16..240 (BT.601)

        bool operator==(Format const&) const = default;
    };

    // Accepts Mono8/10/12/16 and Mono10p/12p/14p, RGB8, BGR8, all four Bayer patterns at 8/10/12/16 bits and
    // 10p/12p/12Packed, YUYV, UYVY, YCbCr422_8, YCbCr601_422_8 in both byte orders, Coord3D_C16 and JPEG. Otherwise
    // returns not_implemented.
    result<Format> format_of(uint32_t pixel_format);

    // Bytes of one line of the image, without its padding.
    std::size_t line_bytes(Format format, uint32_t width);

    // Returns the format of an image of that size or the format_of error. Returns out_of_range for zero dimensions or a
    // misaligned width.
    result<Format> image_format(uint32_t pixel_format, uint32_t width, uint32_t height);

    // As above, for the frame, and out_of_range also for a short payload, empty JPEG data or a size beyond the buffer.
    result<Format> image_format(Frame const& frame);

    struct Region
    {
        uint32_t x;
        uint32_t y;
        uint32_t width;
        uint32_t height;
    };

    // A view of the region in the frame's buffer. Clips the region to the image and aligns it to even Bayer coordinates
    // and whole packing groups. Returns image_format errors, not_implemented for JPEG or out_of_range for a region empty
    // or outside the image, or that alignment leaves empty.
    result<Frame> crop(Frame const& frame, Region region);

    // Decodes count samples from one line (three per RGB pixel, two per YUV pixel). Ignores bits above the sample depth
    // and reads only through the last sample's byte.
    void unpack(Depth depth, uint8_t const* line, std::size_t count, uint16_t* samples);

    // Encodes count samples into one line, the inverse of unpack. Samples must fit the depth. Writes only through the
    // last sample's byte; a packed group cut short by count zeroes its unused bits.
    void pack(Depth depth, uint16_t const* samples, std::size_t count, uint8_t* line);
}

#endif
