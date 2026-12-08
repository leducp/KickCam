#ifndef KICKCAM_PROCESSING_DEMOSAIC_H
#define KICKCAM_PROCESSING_DEMOSAIC_H

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/processing/Converter.h"
#include "kickcam/processing/Format.h"
#include "kickcam/processing/Settings.h"

namespace kickcam::processing
{
    class Jpeg;
    class Rows;

    // An immutable plan can be shared across threads and Demosaic objects. It uses about 16 KB inline and no heap
    // memory. Build a new plan when the settings or sample depth change.
    class Plan
    {
    public:
        Plan(Settings const& settings, Depth depth);

        Settings const& settings() const;
        Depth depth() const;

    private:
        friend class Demosaic;

        Settings settings_;
        Depth depth_;
        int black_; // in samples
        int white_;
        uint16_t up_;   // a sample times up_, or with down_ times down_ / 65536, is an index of the tables
        uint16_t down_;
        std::array<float, 3> factors_;  // linear values per sample above black, ONE being white
        std::array<int16_t, 9> matrix_; // with 12 fraction bits
        std::array<uint8_t, 4081> curve_;
        std::array<std::array<uint8_t, 4096>, 3> codes_;
    };

    // Use one CPU converter per thread. Bayer interpolation mirrors at the edges and applies black, gain and white
    // clipping before interpolation. Fast mode without a matrix applies black and gain after interpolation, which can
    // change clipped values. The matrix mixes linear values before the curve. RGB and YUV convert per pixel. JPEG
    // decodes whole frames, allocates during decoding and keeps Y'CbCr planes sized for the largest image.
    class Demosaic : public Converter
    {
    public:
        Demosaic(uint32_t max_width);
        Demosaic(Demosaic&& other) noexcept;
        Demosaic& operator=(Demosaic&& other) noexcept;
        ~Demosaic() override;

        // Converts all rows on the calling thread with a new plan.
        result<void> convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out) override;

        // Writes rows [first, last) of the output. Use one converter per thread for disjoint row ranges. The result
        // matches a single call. The plan must match the frame depth. Both bounds must be even for 4:2:0 and span the
        // whole image for JPEG. Errors match Converter::convert. max_width limits Bayer inputs and Y'CbCr outputs.
        result<void> convert(Frame const& frame, Plan const& plan, std::span<uint8_t> out, uint32_t first, uint32_t last);

        // Checks a JPEG frame's header before an output is sized from the frame. Returns out_of_range when it gives
        // another size, protocol_error when it is malformed or not_implemented without libjpeg-turbo.
        result<void> jpeg_header(Frame const& frame);

    private:
        void convert_fast(Frame const& frame, Format format, Plan const& plan, Rows const& rows, uint32_t first, uint32_t last);
        void convert_rgb(Frame const& frame, Format format, Plan const& plan, Rows const& rows, uint32_t first, uint32_t last);
        result<void> convert_jpeg(Frame const& frame, Settings const& settings, Rows const& rows, std::span<uint8_t> out);

        uint32_t max_width_;
        std::vector<uint16_t> samples_;
        std::vector<int16_t> rows_;
        std::vector<uint16_t> lines_;
        std::vector<uint16_t> linear_;
        std::vector<uint8_t> planes_;
        std::vector<uint16_t> sites_;
        std::vector<uint8_t> codes_; // two rows of R'G'B' on their way to Y'CbCr
        std::unique_ptr<Jpeg> jpeg_; // from the first JPEG frame
    };
}

#endif
