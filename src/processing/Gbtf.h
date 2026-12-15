#ifndef KICKCAM_PROCESSING_GBTF_H
#define KICKCAM_PROCESSING_GBTF_H

#include <array>
#include <cstdint>
#include <vector>

#include "kickcam/Frame.h"
#include "kickcam/processing/Format.h"
#include "kickcam/processing/Settings.h"

namespace kickcam::processing
{
    // Interpolation::gbtf and Interpolation::mlri on the CPU, in integers that src/processing/demosaic.comp reproduces
    // exactly. Red and blue for gbtf: colour differences along the row or column, or the flatter diagonal. Every step
    // mirrors its inputs at the image edges, folding again on images smaller than its reach.
    // Green: Pekkucuksen and Altunbasak, ICIP 2010, as in section 4.2 of Pekkucuksen's thesis, Georgia Tech, 2011.
    // gbtf red and blue: Hamilton and Adams, Eastman Kodak, US 5,629,734, 1997.
    // mlri red and blue: Kiku, Monno, Tanaka and Okutomi, minimized-Laplacian residual interpolation, SPIE 9023, 2014.
    // mlri weighted fits: Kiku, Monno, Tanaka and Okutomi, beyond color difference, IEEE TIP 25(3), 2016.
    // Full references: docs/guide/processing.md.
    class Gbtf
    {
    public:
        static constexpr uint32_t STRIP = 64;

        Gbtf(uint32_t max_width);

        // Interpolates green for image rows [first, last), at most STRIP of them, and what colours() reads around them.
        // Samples scale as in Malvar-He-Cutler interpolation, then go through srgb_tables().encode.
        void interpolate(Frame const& frame, Format format, std::array<int, 3> const& black, int white,
                         std::array<float, 3> const& factors,
                         Interpolation interpolation, uint32_t first, uint32_t last);

        // sRGB-encoded red, green and blue from 0 to ONE of an interpolated row.
        void colours(uint32_t row, uint16_t* red, uint16_t* green, uint16_t* blue);

    private:
        template<typename T>
        struct Plane
        {
            int apron;   // rows past the strip on each side
            int first{}; // the image row of the first stored row
            std::vector<T> values;
        };

        struct Laplacians
        {
            int16_t green;
            int16_t sample;
        };

        // A 5 x 5 window's fit of one colour's samples as gain * green + offset, the gain in 1 / 2048, and the window's
        // weight: ratio / 2^exponent is proportional to the inverse of its residual cost.
        struct Fit
        {
            int16_t gain;
            int16_t ratio;
            int32_t offset;
            int32_t exponent;
        };

        template<typename T>
        T* line(Plane<T>& plane, int row);
        template<typename T>
        void pad(T* line);
        template<typename T>
        void rows_of(Plane<T>& plane, int top, int bottom, auto&& fill);
        bool site(int x, int y) const;
        void set_reach(int extra);
        void residual_interpolation(int top, int bottom);
        std::array<Fit const*, 5> fits_around(Plane<Fit>& fits, int row);
        int tentative(std::array<Fit const*, 5> const& fits, int x, int green);

        std::size_t stride_;
        int width_{};
        int height_{};
        int red_x_{};
        int red_y_{};
        Interpolation interpolation_{Interpolation::gbtf};
        Plane<int16_t> samples_;
        Plane<int16_t> horizontal_; // quarters of G - R or G - B from Hamilton-Adams estimates along the row
        Plane<int16_t> vertical_;   // and along the column
        Plane<int32_t> across_;     // vertical colour difference gradients summed over five columns
        Plane<int32_t> down_;       // horizontal ones summed over five rows
        Plane<int16_t> greens_;
        Plane<Laplacians> laplacians_;            // halved, at red and blue sites, for mlri
        std::array<Plane<Fit>, 2> fits_;          // red, blue
        std::array<Plane<int32_t>, 2> residuals_; // samples minus their tentative estimate, at their sites
        std::vector<uint16_t> raw_;
        std::vector<int32_t> gradients_;
    };
}

#endif
