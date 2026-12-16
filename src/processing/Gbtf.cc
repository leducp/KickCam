#include "processing/Gbtf.h"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstdlib>

#include "processing/Scaling.h"

namespace kickcam::processing
{
    namespace
    {
        constexpr int PAD = 4;
        // Five summed quarter differences lie within this bound, keeping the weighted sum non-negative.
        constexpr int OFFSET = 5 * 4 * ONE;

        // Rows past the green's reach that mlri reads.
        constexpr int MLRI_REACH = 6;
        // Fit gains lie within +-GAIN and keep FRACTION bits: GAIN << FRACTION fits int16_t, and every sum below fits
        // 32 bits, unsigned where offset to be non-negative.
        constexpr int GAIN = 15;
        constexpr int FRACTION = 11;
        constexpr int UNIT = 1 << FRACTION;
        // Pulls the gain toward 1 where the green is flat.
        constexpr int LAPLACIAN_FLOOR = 640;
        constexpr int COST_FLOOR = 36;
        constexpr int RESIDUAL_LIMIT = 4095;
        // Keeps window predictions non-negative.
        constexpr int PREDICTION = 2 * GAIN * ONE;

        int highest_bit(uint32_t value)
        {
            return std::bit_width(value) - 1;
        }

        int mirror(int i, int size)
        {
            int const period = 2 * (size - 1);
            i = std::abs(i) % period;
            if (i >= size)
            {
                return period - i;
            }
            return i;
        }

        int16_t clamped(int value)
        {
            return static_cast<int16_t>(std::clamp(value, 0, ONE));
        }
    }

    Gbtf::Gbtf(uint32_t max_width)
        : stride_{std::size_t{max_width} + 2 * PAD}
        , laplacians_{5, 0, {}}
        , fits_{{{3, 0, {}}, {3, 0, {}}}}
        , residuals_{{{1, 0, {}}, {1, 0, {}}}}
        , raw_(max_width)
        , gradients_(std::size_t{max_width} + 2 * PAD)
    {
        set_reach(MLRI_REACH);
        auto allocate = [&](auto& plane)
        {
            plane.values.resize(static_cast<std::size_t>(STRIP + 2 * plane.apron) * stride_);
        };
        allocate(samples_);
        allocate(horizontal_);
        allocate(vertical_);
        allocate(across_);
        allocate(down_);
        allocate(greens_);
        allocate(laplacians_);
        for (std::size_t c = 0; c < 2; ++c)
        {
            allocate(fits_[c]);
            allocate(residuals_[c]);
        }
    }

    void Gbtf::set_reach(int extra)
    {
        samples_.apron = 8 + extra;
        horizontal_.apron = 3 + extra;
        vertical_.apron = 6 + extra;
        across_.apron = 5 + extra;
        down_.apron = 1 + extra;
        greens_.apron = 1 + extra;
    }

    template<typename T>
    T* Gbtf::line(Plane<T>& plane, int row)
    {
        int const at = mirror(row, height_) - plane.first;
        assert(at >= 0 and at < static_cast<int>(STRIP) + 2 * plane.apron);
        return plane.values.data() + static_cast<std::size_t>(at) * stride_ + PAD;
    }

    template<typename T>
    void Gbtf::pad(T* line)
    {
        for (int k = 1; k <= PAD; ++k)
        {
            line[-k] = line[mirror(-k, width_)];
            line[width_ - 1 + k] = line[mirror(width_ - 1 + k, width_)];
        }
    }

    // Fills every image row that rows [top - apron, bottom + apron) mirror to.
    template<typename T>
    void Gbtf::rows_of(Plane<T>& plane, int top, int bottom, auto&& fill)
    {
        int low = height_;
        int high = 0;
        for (int row = top - plane.apron; row < bottom + plane.apron; ++row)
        {
            int const at = mirror(row, height_);
            low = std::min(low, at);
            high = std::max(high, at + 1);
        }
        assert(high - low <= static_cast<int>(STRIP) + 2 * plane.apron);
        plane.first = low;
        for (int row = low; row < high; ++row)
        {
            T* const values = line(plane, row);
            fill(row, values);
            pad(values);
        }
    }

    bool Gbtf::site(int x, int y) const
    {
        return ((x ^ red_x_) & 1) == ((y ^ red_y_) & 1);
    }

    void Gbtf::interpolate(Frame const& frame, Format format, std::array<int, 3> const& black, int white,
                           std::array<float, 3> const& factors,
                           Interpolation interpolation, uint32_t first, uint32_t last)
    {
        assert(first < last and last - first <= STRIP and frame.width <= raw_.size());
        width_ = static_cast<int>(frame.width);
        height_ = static_cast<int>(frame.height);
        red_x_ = format.red_x;
        red_y_ = format.red_y;
        interpolation_ = interpolation;
        int extra = 0;
        if (interpolation == Interpolation::mlri)
        {
            extra = MLRI_REACH;
        }
        set_reach(extra);
        int const top = static_cast<int>(first);
        int const bottom = static_cast<int>(last);
        int const width = width_;
        std::size_t const stride = line_bytes(format, frame.width) + frame.padding_x;

        uint16_t const* const encode = srgb_tables().encode.data();
        rows_of(samples_, top, bottom, [&](int row, int16_t* out)
        {
            unpack(format.depth, frame.buffer.data() + static_cast<std::size_t>(row) * stride, frame.width, raw_.data());
            int const y_channel = (row & 1) ^ red_y_;
            for (int x = 0; x < width; ++x)
            {
                std::size_t const channel = static_cast<std::size_t>(((x & 1) ^ red_x_) + y_channel);
                int const a = std::clamp<int>(raw_[static_cast<std::size_t>(x)], black[channel], white) - black[channel];
                float const factor = factors[channel];
                int const linear = std::min(static_cast<int>(static_cast<float>(a) * factor + 0.5f), ONE);
                out[x] = static_cast<int16_t>(encode[linear]);
            }
        });

        // Eqs 25 to 28: G - R or G - B, the estimated channel taken along one axis, in quarters of a sample.
        rows_of(horizontal_, top, bottom, [&](int row, int16_t* out)
        {
            int16_t const* s = line(samples_, row);
            for (int x = 0; x < width; ++x)
            {
                int estimate = 2 * (s[x - 1] + s[x + 1]) - 2 * s[x] - s[x - 2] - s[x + 2];
                if (not site(x, row))
                {
                    estimate = -estimate;
                }
                out[x] = static_cast<int16_t>(estimate);
            }
        });
        rows_of(vertical_, top, bottom, [&](int row, int16_t* out)
        {
            int16_t const* n2 = line(samples_, row - 2);
            int16_t const* n1 = line(samples_, row - 1);
            int16_t const* s = line(samples_, row);
            int16_t const* s1 = line(samples_, row + 1);
            int16_t const* s2 = line(samples_, row + 2);
            for (int x = 0; x < width; ++x)
            {
                int estimate = 2 * (n1[x] + s1[x]) - 2 * s[x] - n2[x] - s2[x];
                if (not site(x, row))
                {
                    estimate = -estimate;
                }
                out[x] = static_cast<int16_t>(estimate);
            }
        });

        // Eq 31, summed over the five columns or rows of the eq 30 windows.
        int32_t* const gradients = gradients_.data() + PAD;
        rows_of(across_, top, bottom, [&](int row, int32_t* out)
        {
            int16_t const* above = line(vertical_, row - 1);
            int16_t const* below = line(vertical_, row + 1);
            for (int x = 0; x < width; ++x)
            {
                gradients[x] = std::abs(above[x] - below[x]);
            }
            pad(gradients);
            for (int x = 0; x < width; ++x)
            {
                out[x] = gradients[x - 2] + gradients[x - 1] + gradients[x] + gradients[x + 1] + gradients[x + 2];
            }
        });
        rows_of(down_, top, bottom, [&](int row, int32_t* out)
        {
            std::fill_n(out, width, 0);
            for (int a = -2; a <= 2; ++a)
            {
                int16_t const* h = line(horizontal_, row + a);
                for (int x = 0; x < width; ++x)
                {
                    out[x] += std::abs(h[x - 1] - h[x + 1]);
                }
            }
        });

        // Eqs 29, 30 and 32: each side's mean difference weighted by the inverse square of its gradient sum.
        rows_of(greens_, top, bottom, [&](int row, int16_t* out)
        {
            std::array<int32_t const*, 9> across;
            std::array<int16_t const*, 9> vertical;
            for (int a = -4; a <= 4; ++a)
            {
                across[static_cast<std::size_t>(a + 4)] = line(across_, row + a);
                vertical[static_cast<std::size_t>(a + 4)] = line(vertical_, row + a);
            }
            int32_t const* down = line(down_, row);
            int16_t const* h = line(horizontal_, row);
            int16_t const* s = line(samples_, row);
            int16_t const* north = line(samples_, row - 1);
            int16_t const* south = line(samples_, row + 1);
            for (int x = 0; x < width; ++x)
            {
                if (not site(x, row))
                {
                    out[x] = s[x];
                    continue;
                }
                std::array<int, 4> totals{1, 1, 1, 1}; // north, south, west, east
                std::array<int, 4> means{OFFSET, OFFSET, OFFSET, OFFSET};
                for (std::size_t k = 0; k < 5; ++k)
                {
                    totals[0] += across[k][x];
                    totals[1] += across[k + 4][x];
                    means[0] += vertical[k][x];
                    means[1] += vertical[k + 4][x];
                    int const b = static_cast<int>(k);
                    totals[2] += down[x - 4 + b];
                    totals[3] += down[x + b];
                    means[2] += h[x - 4 + b];
                    means[3] += h[x + b];
                }
                uint32_t const least = static_cast<uint32_t>(std::min({totals[0], totals[1], totals[2], totals[3]}));
                int sum = 0;
                int weights = 0;
                for (std::size_t k = 0; k < 4; ++k)
                {
                    uint32_t const ratio = (least << 12) / static_cast<uint32_t>(totals[k]);
                    int const weight = static_cast<int>((ratio * ratio) >> 14);
                    sum += weight * means[k];
                    weights += weight;
                }
                int const divisor = 20 * weights;
                int const green = s[x] + (2 * sum + divisor) / (2 * divisor) - ONE;
                // Bound at R/B: thin saturated lines undershoot; diagonals relax it along thin dark lines.
                int const low = std::min({north[x], south[x], s[x - 1], s[x + 1]});
                int const high = std::max({north[x], south[x], s[x - 1], s[x + 1]});
                int const margin = (high - low) / 2;
                int const diagonals = std::abs(north[x - 1] + south[x + 1] - north[x + 1] - south[x - 1]) / 2;
                out[x] = clamped(std::clamp(green, low - margin - diagonals, high + margin));
            }
        });
        if (interpolation_ == Interpolation::mlri)
        {
            residual_interpolation(top, bottom);
        }
    }

    // Per colour: a fit in the 5 x 5 window around every pixel, the gain minimising the window's squared Laplacian
    // residuals at its samples (eq 6), the offset their squared residuals (eq 7); then the samples' residuals against
    // the weighted mean of the fits around them (eqs 8 to 10), which colours() interpolates bilinearly.
    void Gbtf::residual_interpolation(int top, int bottom)
    {
        int const width = width_;
        rows_of(laplacians_, top, bottom, [&](int row, Laplacians* out)
        {
            int16_t const* s = line(samples_, row);
            int16_t const* sn = line(samples_, row - 2);
            int16_t const* ss = line(samples_, row + 2);
            int16_t const* g = line(greens_, row);
            int16_t const* gn = line(greens_, row - 2);
            int16_t const* gs = line(greens_, row + 2);
            for (int x = 0; x < width; ++x)
            {
                out[x] = {};
                if (site(x, row))
                {
                    out[x].green = static_cast<int16_t>((4 * g[x] - g[x - 2] - g[x + 2] - gn[x] - gs[x]) >> 1);
                    out[x].sample = static_cast<int16_t>((4 * s[x] - s[x - 2] - s[x + 2] - sn[x] - ss[x]) >> 1);
                }
            }
        });

        for (std::size_t c = 0; c < 2; ++c)
        {
            int const colour_x = red_x_ ^ static_cast<int>(c);
            int const colour_y = red_y_ ^ static_cast<int>(c);
            rows_of(fits_[c], top, bottom, [&](int row, Fit* out)
            {
                std::array<Laplacians const*, 3> l{};
                std::array<int16_t const*, 3> s{};
                std::array<int16_t const*, 3> g{};
                std::size_t count = 0;
                for (int y = row - 2; y <= row + 2; ++y)
                {
                    if (((y ^ colour_y) & 1) == 0)
                    {
                        l[count] = line(laplacians_, y);
                        s[count] = line(samples_, y);
                        g[count] = line(greens_, y);
                        ++count;
                    }
                }
                for (int x = 0; x < width; ++x)
                {
                    int const left = x - 2 + ((x ^ colour_x) & 1);
                    int n = 0;
                    int greens = 0;
                    int samples = 0;
                    int energy = LAPLACIAN_FLOOR;
                    int product = LAPLACIAN_FLOOR;
                    for (std::size_t k = 0; k < count; ++k)
                    {
                        for (int i = left; i <= x + 2; i += 2)
                        {
                            energy += l[k][i].green * l[k][i].green;
                            product += l[k][i].green * l[k][i].sample;
                            greens += g[k][i];
                            samples += s[k][i];
                            ++n;
                        }
                    }
                    int const shift = std::max(highest_bit(static_cast<uint32_t>(energy)) - 14, 0);
                    int const divisor = energy >> shift;
                    uint32_t const numerator = static_cast<uint32_t>(
                        std::clamp(product >> shift, -GAIN * divisor, GAIN * divisor) + GAIN * divisor);
                    uint32_t const half = static_cast<uint32_t>(divisor / 2);
                    int const gain = static_cast<int>((numerator * UNIT + half) / static_cast<uint32_t>(divisor)) - GAIN * UNIT;
                    uint32_t const scaled = static_cast<uint32_t>(samples * UNIT)
                                            - static_cast<uint32_t>(gain) * static_cast<uint32_t>(greens)
                                            + static_cast<uint32_t>(GAIN * UNIT * ONE * n);
                    uint32_t const units = static_cast<uint32_t>(n * UNIT);
                    int const offset = static_cast<int>((scaled + units / 2) / units) - GAIN * ONE;

                    uint32_t total = 0;
                    for (std::size_t k = 0; k < count; ++k)
                    {
                        for (int i = left; i <= x + 2; i += 2)
                        {
                            int const e = std::clamp(s[k][i] - ((gain * g[k][i] + UNIT / 2) >> FRACTION) - offset,
                                                     -RESIDUAL_LIMIT, RESIDUAL_LIMIT);
                            total += static_cast<uint32_t>(e * e);
                        }
                    }
                    // Eq 10's mean over the window's samples, times 36: n is 4, 6 or 9.
                    uint32_t const cost = total * static_cast<uint32_t>(36 / n) + COST_FLOOR;
                    int const exponent = highest_bit(cost);
                    uint32_t mantissa = cost << (10 - std::min(exponent, 10));
                    if (exponent > 10)
                    {
                        mantissa = cost >> (exponent - 10);
                    }
                    out[x] = {static_cast<int16_t>(gain), static_cast<int16_t>((1u << 19) / mantissa), offset, exponent};
                }
            });

            rows_of(residuals_[c], top, bottom, [&](int row, int32_t* out)
            {
                std::array<Fit const*, 5> const fits = fits_around(fits_[c], row);
                int16_t const* s = line(samples_, row);
                int16_t const* g = line(greens_, row);
                bool const colour_row = ((row ^ colour_y) & 1) == 0;
                for (int x = 0; x < width; ++x)
                {
                    out[x] = 0;
                    if (colour_row and ((x ^ colour_x) & 1) == 0)
                    {
                        out[x] = s[x] - tentative(fits, x, g[x]);
                    }
                }
            });
        }
    }

    std::array<Gbtf::Fit const*, 5> Gbtf::fits_around(Plane<Fit>& fits, int row)
    {
        std::array<Fit const*, 5> around;
        for (int a = -2; a <= 2; ++a)
        {
            around[static_cast<std::size_t>(a + 2)] = line(fits, row + a);
        }
        return around;
    }

    // Eqs 8 and 9, as the weighted mean of the windows' predictions at the pixel. Weights are relative to the cheapest
    // window's, at most 512, which keeps the sums within 32 bits.
    int Gbtf::tentative(std::array<Fit const*, 5> const& f, int x, int green)
    {
        int least = 31;
        for (Fit const* r : f)
        {
            for (int b = -2; b <= 2; ++b)
            {
                least = std::min(least, r[x + b].exponent);
            }
        }
        uint32_t predictions = 0;
        uint32_t weights = 0;
        for (Fit const* r : f)
        {
            for (int b = -2; b <= 2; ++b)
            {
                Fit const& fit = r[x + b];
                uint32_t const weight = static_cast<uint32_t>(fit.ratio >> (fit.exponent - least));
                int const prediction = ((fit.gain * green + UNIT / 2) >> FRACTION) + fit.offset + PREDICTION;
                predictions += weight * static_cast<uint32_t>(prediction);
                weights += weight;
            }
        }
        return static_cast<int>((predictions + weights / 2) / weights) - PREDICTION;
    }

    void Gbtf::colours(uint32_t row, uint16_t* red, uint16_t* green, uint16_t* blue)
    {
        int const y = static_cast<int>(row);
        int const width = width_;
        bool const red_row = ((y ^ red_y_) & 1) == 0;
        int16_t const* s = line(samples_, y);
        int16_t const* g = line(greens_, y);
        for (int x = 0; x < width; ++x)
        {
            green[x] = static_cast<uint16_t>(g[x]);
        }

        if (interpolation_ == Interpolation::mlri)
        {
            std::array<uint16_t*, 2> const outputs{red, blue};
            for (std::size_t c = 0; c < 2; ++c)
            {
                int const colour_x = red_x_ ^ static_cast<int>(c);
                bool const row_has = ((y ^ red_y_ ^ static_cast<int>(c)) & 1) == 0;
                std::array<Fit const*, 5> const fits = fits_around(fits_[c], y);
                int32_t const* n = line(residuals_[c], y - 1);
                int32_t const* r = line(residuals_[c], y);
                int32_t const* b = line(residuals_[c], y + 1);
                for (int x = 0; x < width; ++x)
                {
                    bool const column_has = ((x ^ colour_x) & 1) == 0;
                    int value = s[x];
                    if (not row_has or not column_has)
                    {
                        int residual = (n[x - 1] + n[x + 1] + b[x - 1] + b[x + 1] + 2) >> 2;
                        if (row_has)
                        {
                            residual = (r[x - 1] + r[x + 1] + 1) >> 1;
                        }
                        else if (column_has)
                        {
                            residual = (n[x] + b[x] + 1) >> 1;
                        }
                        value = clamped(tentative(fits, x, g[x]) + residual);
                    }
                    outputs[c][x] = static_cast<uint16_t>(value);
                }
            }
            return;
        }

        int16_t const* sn = line(samples_, y - 1);
        int16_t const* ss = line(samples_, y + 1);
        int16_t const* gn = line(greens_, y - 1);
        int16_t const* gs = line(greens_, y + 1);
        auto fill = [&](bool row_has, uint16_t* out)
        {
            for (int x = 0; x < width; ++x)
            {
                int value = s[x];
                if (not site(x, y))
                {
                    if (row_has)
                    {
                        value = (s[x - 1] + s[x + 1] + 2 * g[x] - g[x - 1] - g[x + 1] + 1) >> 1;
                    }
                    else
                    {
                        value = (sn[x] + ss[x] + 2 * g[x] - gn[x] - gs[x] + 1) >> 1;
                    }
                }
                else if (not row_has)
                {
                    int const negative = std::abs(2 * g[x] - gn[x - 1] - gs[x + 1]) + std::abs(sn[x - 1] - ss[x + 1]);
                    int const positive = std::abs(2 * g[x] - gn[x + 1] - gs[x - 1]) + std::abs(sn[x + 1] - ss[x - 1]);
                    if (negative < positive)
                    {
                        value = (sn[x - 1] + ss[x + 1] + 2 * g[x] - gn[x - 1] - gs[x + 1] + 1) >> 1;
                    }
                    else if (positive < negative)
                    {
                        value = (sn[x + 1] + ss[x - 1] + 2 * g[x] - gn[x + 1] - gs[x - 1] + 1) >> 1;
                    }
                    else
                    {
                        value = (sn[x - 1] + ss[x + 1] + sn[x + 1] + ss[x - 1] + 4 * g[x] - gn[x - 1] - gs[x + 1] - gn[x + 1]
                                 - gs[x - 1] + 2) >> 2;
                    }
                }
                out[x] = static_cast<uint16_t>(clamped(value));
            }
        };
        fill(red_row, red);
        fill(not red_row, blue);
    }
}
