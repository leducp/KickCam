#ifndef KICKCAM_PROCESSING_JPEG_H
#define KICKCAM_PROCESSING_JPEG_H

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"

namespace kickcam::processing
{
    // MJPEG frames can omit Huffman tables and use the standard tables. Returns out_of_range for a size mismatch,
    // protocol_error for decode failure or more than 100 progressive scans, or not_implemented without libjpeg-turbo.
    // Decoder warnings still produce an image. Failure leaves the next frame usable.
    class Jpeg
    {
    public:
        Jpeg() = default;
        ~Jpeg();

        Jpeg(Jpeg const&) = delete;
        Jpeg& operator=(Jpeg const&) = delete;

        // libjpeg-turbo's fast inverse DCT for the next decodes: faster, slightly less accurate.
        void set_fast_dct(bool fast);

        // Reads only the header and checks its size against the frame's.
        result<void> header(Frame const& frame);

        result<void> decode(Frame const& frame, bool bgr, bool reverse_x, bool reverse_y, std::span<uint8_t> out);

        // Keeps Y, Cb and Cr planes for row(). Returns not_implemented unless the JPEG is Y'CbCr or greyscale.
        result<void> decode(Frame const& frame);

        // Repeats shared chroma for each pixel in row y and applies reverse_x.
        void row(uint32_t y, bool reverse_x, uint8_t* line) const;

        // The planes of the last decode(frame), valid until the next one. Chroma covers 2^shift_x pixels across and
        // 2^shift_y lines; no chroma planes for greyscale.
        struct Planes
        {
            std::array<uint8_t const*, 3> plane;
            std::array<int, 3> stride;
            int shift_x;
            int shift_y;
        };
        Planes planes() const;

    private:
        [[maybe_unused]] void* handle_{nullptr}; // unused without libjpeg-turbo, as the members below
        [[maybe_unused]] std::vector<uint8_t> planes_;
        [[maybe_unused]] std::array<uint8_t const*, 3> plane_{}; // no chroma for greyscale
        [[maybe_unused]] std::array<int, 3> stride_{};
        [[maybe_unused]] uint32_t width_{0};
        [[maybe_unused]] int shift_x_{0}; // of a pixel's coordinates to its chroma's
        [[maybe_unused]] int shift_y_{0};
        [[maybe_unused]] bool fast_dct_{false};
    };
}

#endif
