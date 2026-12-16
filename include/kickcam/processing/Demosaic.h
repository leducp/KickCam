#ifndef KICKCAM_PROCESSING_DEMOSAIC_H
#define KICKCAM_PROCESSING_DEMOSAIC_H

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/processing/Format.h"
#include "kickcam/processing/Settings.h"

namespace kickcam::processing
{
    class Gbtf;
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
        std::array<int, 3> black_; // in samples, for red, green and blue samples
        int white_;
        uint16_t up_;   // a sample times up_, or with down_ times down_ / 65536, is an index of the tables
        uint16_t down_;
        std::array<float, 3> factors_;  // linear values per sample above black, ONE being white
        std::array<int16_t, 9> matrix_; // with 12 fraction bits
        std::array<uint8_t, 4081> curve_; // of sRGB-encoded values for gbtf and mlri without a matrix
        std::array<std::array<uint8_t, 4096>, 3> codes_;
    };

    // Use one CPU converter per thread. Bayer interpolation mirrors at the edges and applies black, gain and white
    // clipping before interpolation. Bilinear interpolation without a matrix or false colour filter applies black and
    // gain after interpolation, which can change clipped values. The matrix mixes linear values before the curve. RGB
    // and YUV convert per pixel. JPEG decodes whole frames, allocates during decoding and keeps Y'CbCr planes sized for
    // the largest image. The first frame with GBTF or a false colour filter allocates their buffers.
    class Demosaic
    {
    public:
        Demosaic(uint32_t max_width);
        Demosaic(Demosaic&& other) noexcept;
        Demosaic& operator=(Demosaic&& other) noexcept;
        ~Demosaic();

        // Keeps the plan until the settings or the frame depth change.
        result<void> convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out);

        // Writes rows [first, last) of the output. Use one converter per thread for disjoint row ranges. The result
        // matches a single call. The plan must match the frame depth. Both bounds must be even for 4:2:0 and span the
        // whole image for JPEG. Errors are those of Settings.h. max_width limits Bayer inputs and Y'CbCr outputs.
        result<void> convert(Frame const& frame, Plan const& plan, std::span<uint8_t> out, uint32_t first, uint32_t last);

        // The error convert returns for a frame of that format and size with these settings, payload and output long
        // enough: a UI can disable settings with Error::message(). JPEG content can still fail decoding.
        result<void> admits(uint32_t pixel_format, uint32_t width, uint32_t height, Settings const& settings) const;

    private:
        void convert_bilinear(Frame const& frame, Format format, Plan const& plan, Rows const& rows, uint32_t first, uint32_t last);
        void convert_gbtf(Frame const& frame, Format format, Plan const& plan, Rows const& rows, uint32_t first, uint32_t last);
        void convert_rgb(Frame const& frame, Format format, Plan const& plan, Rows const& rows, uint32_t first, uint32_t last);
        result<void> convert_jpeg(Frame const& frame, Settings const& settings, Rows const& rows, std::span<uint8_t> out);
        // Writes output row y from green and colour differences, sRGB-encoded for gbtf and mlri. Mixing overwrites
        // green.
        void emit(Plan const& plan, Rows const& rows, uint32_t y, std::size_t width, uint16_t* green, int16_t const* red_green,
                  int16_t const* blue_green);

        uint32_t max_width_;
        Plan plan_{Settings{}, Depth::bits8}; // of the last convert(frame, settings, out)
        std::vector<uint16_t> samples_;
        std::vector<int16_t> rows_;
        std::vector<uint16_t> lines_;
        std::vector<uint16_t> linear_;
        std::vector<uint8_t> planes_;
        std::vector<uint16_t> sites_;
        std::vector<uint16_t> greens_; // false colour filters: green rows, then R-G and B-G rows of each step
        std::vector<int16_t> differences_;
        std::vector<int32_t> sums_;
        std::vector<uint8_t> codes_; // two rows of R'G'B' on their way to Y'CbCr
        std::unique_ptr<Jpeg> jpeg_; // from the first JPEG frame
        std::unique_ptr<Gbtf> gbtf_; // from the first GBTF frame
    };
}

#endif
