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

    // Settings prepared for frames of one sample depth: the curve, the colour matrix, and for the fast quality without a
    // colour matrix per-channel tables that fold the black level, the gains and the curve. Read-only once built: one plan
    // serves any number of Demosaic objects on any threads. It holds no heap memory (about 16 KB inline); the caller
    // builds another when the settings or the depth change.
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

    // Converts Bayer frames to 8-bit colour, mirroring the image across its edges. The black level and the gains apply
    // before the interpolation, and samples past white saturate there; the colour matrix then mixes linear values, and
    // the curve encodes them. Without a colour matrix, the fast quality applies the black level and the gains after its
    // interpolation: the same values, but where black or a gain clips them.
    // RGB and YUV 4:2:2 frames convert pixel by pixel, as Converter describes. JPEG frames decode whole; libjpeg-turbo
    // allocates while it decodes, and the planes of a Y'CbCr output grow to the largest image.
    // The CPU backend. Holds the scratch rows of one conversion at a time: one object per thread.
    class Demosaic : public Converter
    {
    public:
        Demosaic(uint32_t max_width);
        Demosaic(Demosaic&& other) noexcept;
        Demosaic& operator=(Demosaic&& other) noexcept;
        ~Demosaic() override;

        // All rows from the calling thread, through a plan built for this call.
        result<void> convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out) override;

        // Writes rows [first, last) of `out`, the image Converter describes. Calls over rows that partition the image,
        // from any threads with one object each, write what a single call writes. For a 4:2:0 output, first and last
        // must be even; for a JPEG frame, they span the image. The frame's depth must be the plan's.
        // Fails as Converter::convert, max_width being the maximum width of Bayer frames and of Y'CbCr outputs.
        result<void> convert(Frame const& frame, Plan const& plan, std::span<uint8_t> out, uint32_t first, uint32_t last);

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
