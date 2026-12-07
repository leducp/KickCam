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
    // Decodes JPEG frames with libjpeg-turbo, as MJPEG cameras send them: a frame without Huffman tables takes the
    // standard ones. A decode fails with out_of_range when the image is not of the frame's size and protocol_error when
    // it does not decode; a damaged image, which the decoder only warns about, still decodes. A failure does not affect
    // the next frames. Built without libjpeg-turbo, every decode fails with not_implemented.
    class Jpeg
    {
    public:
        Jpeg() = default;
        ~Jpeg();

        Jpeg(Jpeg const&) = delete;
        Jpeg& operator=(Jpeg const&) = delete;

        // Into `out`, RGB8 or with bgr BGR8, mirrored as asked.
        result<void> decode(Frame const& frame, bool bgr, bool reverse_x, bool reverse_y, std::span<uint8_t> out);

        // Into planes of Y, Cb and Cr as the image holds them, which `row` reads. not_implemented for an image neither
        // Y'CbCr nor greyscale.
        result<void> decode(Frame const& frame);

        // Line y of the planes: Y, Cb and Cr of each pixel, a chroma sample repeated over the pixels sharing it,
        // mirrored with reverse_x.
        void row(uint32_t y, bool reverse_x, uint8_t* line) const;

    private:
        result<void> header(Frame const& frame);

        [[maybe_unused]] void* handle_{nullptr}; // unused without libjpeg-turbo, as the members below
        [[maybe_unused]] std::vector<uint8_t> planes_;
        [[maybe_unused]] std::array<uint8_t const*, 3> plane_{}; // no chroma for greyscale
        [[maybe_unused]] std::array<int, 3> stride_{};
        [[maybe_unused]] uint32_t width_{0};
        [[maybe_unused]] int shift_x_{0}; // of a pixel's coordinates to its chroma's
        [[maybe_unused]] int shift_y_{0};
    };
}

#endif
