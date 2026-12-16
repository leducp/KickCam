#include "kickcam/processing/Demosaic.h"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <utility>

#include "kickcam/processing/Format.h"
#include "processing/Gbtf.h"
#include "processing/Jpeg.h"
#include "processing/Scaling.h"

namespace kickcam::processing
{
    namespace
    {
        // Apple Clang 21 drops __restrict on C++ parameters. __restrict__ avoids per-row alias checks.

        // Each even or odd half-row has one mirrored sample at each end to preserve the Bayer pattern.
        using Window = std::array<std::array<int16_t const*, 2>, 5>;

        // Mirrors as often as needed: false colour filters reach past a small image's opposite edge.
        int reflect(int i, int size)
        {
            if (i >= 0 and i < size)
            {
                return i;
            }
            int const period = 2 * (size - 1);
            i %= period;
            if (i < 0)
            {
                i += period;
            }
            if (i >= size)
            {
                return period - i;
            }
            return i;
        }

        void scale(uint16_t const* samples, std::size_t pairs, int even_black, int odd_black, int white, float even_factor,
                   float odd_factor, int16_t* even, int16_t* odd)
        {
            for (std::size_t i = 0; i < pairs; ++i)
            {
                int const a = std::clamp<int>(samples[2 * i], even_black, white) - even_black;
                int const b = std::clamp<int>(samples[2 * i + 1], odd_black, white) - odd_black;
                even[i] = static_cast<int16_t>(std::min(static_cast<int>(static_cast<float>(a) * even_factor + 0.5f), ONE));
                odd[i] = static_cast<int16_t>(std::min(static_cast<int>(static_cast<float>(b) * odd_factor + 0.5f), ONE));
            }
            std::size_t const last = pairs - 1;
            even[-1] = even[1];
            odd[-1] = odd[0];
            even[pairs] = even[last];
            odd[pairs] = odd[last - 1];
        }

        // Only Malvar-He-Cutler sums can leave [0, ONE]. Clamping in int16 keeps Clang's 16-bit lanes.
        void put(int16_t quarters, uint8_t& code)
        {
            code = static_cast<uint8_t>(std::clamp<int16_t>(static_cast<int16_t>((quarters + 32) >> 6), 0, 255));
        }

        void put(int16_t quarters, uint16_t& linear)
        {
            linear = static_cast<uint16_t>(std::clamp<int16_t>(static_cast<int16_t>((quarters + 2) >> 2), 0, ONE));
        }

        // Halving before the Laplacian correction keeps sums within int16. Clang needs separate __restrict__ planes and
        // an out-of-line kernel to vectorise.
        template<typename T>
        [[gnu::noinline]] void interpolate(Window const& rows, int colour, std::size_t pairs, T* __restrict__ c_own,
                                           T* __restrict__ c_green, T* __restrict__ c_other, T* __restrict__ g_own,
                                           T* __restrict__ g_green, T* __restrict__ g_other)
        {
            int const green = 1 - colour;
            int16_t const* c = rows[2][colour];
            int16_t const* g = rows[2][green];
            int16_t const* n1c = rows[1][colour];
            int16_t const* n1g = rows[1][green];
            int16_t const* s1c = rows[3][colour];
            int16_t const* s1g = rows[3][green];
            int16_t const* n2c = rows[0][colour];
            int16_t const* n2g = rows[0][green];
            int16_t const* s2c = rows[4][colour];
            int16_t const* s2g = rows[4][green];
            std::ptrdiff_t const to_green = colour - 1;
            std::ptrdiff_t const to_colour = -colour;
            std::ptrdiff_t const count = static_cast<std::ptrdiff_t>(pairs);
            for (std::ptrdiff_t i = 0; i < count; ++i)
            {
                std::ptrdiff_t const w = i + to_green;
                std::ptrdiff_t const v = i + to_colour;
                int16_t greens = n1c[i] + s1c[i] + g[w] + g[w + 1];
                int16_t others = n1g[w] + n1g[w + 1] + s1g[w] + s1g[w + 1];
                int16_t across = 2 * (c[v] + c[v + 1]);
                int16_t along = 2 * (n1g[i] + s1g[i]);
                int16_t const laplacian = 4 * c[i] - (n2c[i] + s2c[i] + c[i - 1] + c[i + 1]);
                greens += laplacian >> 1;
                others += 3 * ((laplacian + 2) >> 2);
                int16_t const corners = n1c[v] + n1c[v + 1] + s1c[v] + s1c[v + 1];
                int16_t const far_x = g[i - 1] + g[i + 1];
                int16_t const far_y = n2g[i] + s2g[i];
                int16_t const horizontal = 5 * g[i] - far_x - corners + (far_y >> 1);
                int16_t const vertical = 5 * g[i] - far_y - corners + (far_x >> 1);
                across += (horizontal + 1) >> 1;
                along += (vertical + 1) >> 1;
                put(4 * c[i], c_own[i]);
                put(greens, c_green[i]);
                put(others, c_other[i]);
                put(across, g_own[i]);
                put(4 * g[i], g_green[i]);
                put(along, g_other[i]);
            }
        }

        template<typename T>
        void interpolate(Window const& rows, int colour, std::size_t pairs, T* planes)
        {
            interpolate(rows, colour, pairs, planes, planes + pairs, planes + 2 * pairs, planes + 3 * pairs, planes + 4 * pairs,
                        planes + 5 * pairs);
        }

        // A row of interpolated planes, as interpolate() orders them, to G, R-G and B-G in column order, each
        // difference mirrored one column past both ends.
        void split(uint16_t const* planes, int colour, int blue_row, std::size_t pairs, uint16_t* __restrict__ green,
                   int16_t* __restrict__ red_green, int16_t* __restrict__ blue_green)
        {
            for (int pixel = 0; pixel < 2; ++pixel)
            {
                uint16_t const* own = planes + 3 * pairs;
                if (pixel == colour)
                {
                    own = planes;
                }
                uint16_t const* g = own + pairs;
                uint16_t const* red = own;
                uint16_t const* blue = own + 2 * pairs;
                if (blue_row == 1)
                {
                    std::swap(red, blue);
                }
                for (std::size_t i = 0; i < pairs; ++i)
                {
                    std::size_t const x = 2 * i + static_cast<std::size_t>(pixel);
                    green[x] = g[i];
                    red_green[x] = static_cast<int16_t>(red[i] - g[i]);
                    blue_green[x] = static_cast<int16_t>(blue[i] - g[i]);
                }
            }
            std::size_t const width = 2 * pairs;
            for (int16_t* difference : {red_green, blue_green})
            {
                difference[-1] = difference[1];
                difference[width] = difference[width - 2];
            }
        }

        // A false colour pass on a colour difference: its 3 x 3 median, clipped to keep green plus it within [0, ONE].
        [[gnu::noinline]] void median(int16_t const* __restrict__ above, int16_t const* __restrict__ line,
                                      int16_t const* __restrict__ below, uint16_t const* __restrict__ green,
                                      std::size_t width, int16_t* __restrict__ out)
        {
            auto order = [](int16_t& a, int16_t& b)
            {
                int16_t const low = std::min(a, b);
                b = std::max(a, b);
                a = low;
            };
            for (std::ptrdiff_t x = 0; x < static_cast<std::ptrdiff_t>(width); ++x)
            {
                int16_t p0 = above[x - 1];
                int16_t p1 = above[x];
                int16_t p2 = above[x + 1];
                int16_t p3 = line[x - 1];
                int16_t p4 = line[x];
                int16_t p5 = line[x + 1];
                int16_t p6 = below[x - 1];
                int16_t p7 = below[x];
                int16_t p8 = below[x + 1];
                order(p1, p2);
                order(p4, p5);
                order(p7, p8);
                order(p0, p1);
                order(p3, p4);
                order(p6, p7);
                order(p1, p2);
                order(p4, p5);
                order(p7, p8);
                order(p0, p3);
                order(p5, p8);
                order(p4, p7);
                order(p3, p6);
                order(p1, p4);
                order(p2, p5);
                order(p4, p7);
                order(p4, p2);
                order(p6, p4);
                order(p4, p2);
                int16_t const g = static_cast<int16_t>(green[x]);
                out[x] = static_cast<int16_t>(std::clamp<int16_t>(static_cast<int16_t>(g + p4), 0, ONE) - g);
            }
            out[-1] = out[1];
            out[width] = out[width - 2];
        }

        void join(uint16_t const* __restrict__ green, int16_t const* __restrict__ difference, std::size_t width,
                  uint16_t* __restrict__ out)
        {
            for (std::size_t x = 0; x < width; ++x)
            {
                out[x] = static_cast<uint16_t>(green[x] + difference[x]);
            }
        }

        // Rows of red, green and blue to R-G and B-G, each mirrored one column past both ends.
        void subtract(uint16_t const* __restrict__ red, uint16_t const* __restrict__ green, uint16_t const* __restrict__ blue,
                      std::size_t width, int16_t* __restrict__ red_green, int16_t* __restrict__ blue_green)
        {
            for (std::size_t x = 0; x < width; ++x)
            {
                red_green[x] = static_cast<int16_t>(red[x] - green[x]);
                blue_green[x] = static_cast<int16_t>(blue[x] - green[x]);
            }
            for (int16_t* difference : {red_green, blue_green})
            {
                difference[-1] = difference[1];
                difference[width] = difference[width - 2];
            }
        }

        std::size_t slot(int t, int count)
        {
            return static_cast<std::size_t>((t % count + count) % count);
        }

        // Rows of G, R-G and B-G on their way through median passes. Interpolation leads the output by `passes` rows and
        // pass k by passes - k rows: row t of pass k needs rows t - 1 to t + 1 of pass k - 1.
        class Median
        {
        public:
            Median(int passes, std::size_t width, std::size_t max_width, std::vector<uint16_t>& greens,
                   std::vector<int16_t>& differences)
                : passes_{passes}
                , width_{width}
                , padded_{width + 2}
            {
                std::size_t const rows = static_cast<std::size_t>(passes + 1);
                if (greens.size() < rows * max_width)
                {
                    greens.resize(rows * max_width);
                }
                if (differences.size() < rows * 3 * 2 * (max_width + 2))
                {
                    differences.resize(rows * 3 * 2 * (max_width + 2));
                }
                greens_ = greens.data();
                differences_ = differences.data();
            }

            // Calls produce(t, green, red_green, blue_green) for t from -passes, then emit(y, green, red_green,
            // blue_green) for each output row y from first to last, row t = y - first once filtered.
            template<typename Produce, typename Emit>
            void run(uint32_t first, uint32_t last, Produce&& produce, Emit&& emit)
            {
                uint32_t y = first;
                for (int t = -passes_; y < last; ++t)
                {
                    produce(t, green(t), difference(0, t, 0), difference(0, t, 1));
                    for (int pass = 1; pass <= passes_; ++pass)
                    {
                        int const at = t - pass;
                        if (at < pass - passes_)
                        {
                            break;
                        }
                        for (std::size_t which = 0; which < 2; ++which)
                        {
                            median(difference(pass - 1, at - 1, which), difference(pass - 1, at, which),
                                   difference(pass - 1, at + 1, which), green(at), width_, difference(pass, at, which));
                        }
                    }
                    if (t >= passes_)
                    {
                        int const done = t - passes_;
                        emit(y, green(done), difference(passes_, done, 0), difference(passes_, done, 1));
                        ++y;
                    }
                }
            }

        private:
            uint16_t* green(int t)
            {
                return greens_ + slot(t, passes_ + 1) * width_;
            }

            int16_t* difference(int pass, int t, std::size_t which)
            {
                std::size_t const row = static_cast<std::size_t>(pass) * 3 + slot(t, 3);
                return differences_ + (2 * row + which) * padded_ + 1;
            }

            int passes_;
            std::size_t width_;
            std::size_t padded_;
            uint16_t* greens_;
            int16_t* differences_;
        };

        // He, Sun and Tang's guided filter (ECCV 2010) over SIDE x SIDE boxes, in integers that demosaic.comp
        // reproduces, each pixel taking the mean of its windows' fits weighted by 1 / (var(d) + eps), a weighting of
        // KickCam's own: theirs is uniform. Variances and covariances take G / 4 and d / 4 to stay within 32 bits, and
        // come times AREA^2 from the sums: epsilon is eps = 1024 squared samples in those units.
        constexpr int SLOPE_LIMIT = 4 << 12;
        constexpr int32_t WEIGHT_LIMIT = 4096;
        constexpr int32_t OFFSET_LIMIT = 20480; // past any b
        constexpr std::size_t GUIDED_SUMS = 11;
        constexpr std::size_t FITS = 6;         // a, b and weight of R-G, then of B-G

        template<std::size_t SIDE>
        struct Box
        {
            static constexpr int RADIUS = static_cast<int>(SIDE / 2);
            static constexpr int32_t AREA = static_cast<int32_t>(SIDE * SIDE);
            static constexpr uint32_t EPSILON = static_cast<uint32_t>(AREA * AREA) * 1024 / 16;
            // Interpolation leads the output by LAG rows: the fits of row t need rows t - RADIUS to t + RADIUS, the output
            // row t the fits of rows t - RADIUS to t + RADIUS.
            static constexpr int LAG = 2 * RADIUS;

            using Rows = std::array<int16_t const*, SIDE>;

            // Rounds sum / AREA, for sums within AREA * 65535.
            static int32_t mean_of(int32_t sum)
            {
                return static_cast<int32_t>(static_cast<uint32_t>(sum + AREA / 2 + AREA * 65536) / static_cast<uint32_t>(AREA)) - 65536;
            }

            static int32_t box(int32_t const* sums)
            {
                int32_t total = 0;
                for (int k = -RADIUS; k <= RADIUS; ++k)
                {
                    total += sums[k];
                }
                return total;
            }
        };

        // Signed: x86-64's baseline converts only signed 32-bit integers to doubles in vectors.
        double exact(int32_t value)
        {
            return static_cast<double>(value);
        }

        // Quotients below 2^16 of divisors below 2^30 come out exact: the rounding error of the division stays far below the
        // distance to the next integer.

        // round(4096 * covariance / denominator) within +-SLOPE_LIMIT, the denominator from 2^12 to 2^30.
        int32_t slope(int32_t covariance, uint32_t denominator)
        {
            int32_t const magnitude = std::abs(covariance);
            int32_t const divisor = static_cast<int32_t>(denominator);
            double const quotient = (exact(magnitude) * 4096.0 + exact(divisor / 2)) / exact(divisor);
            int32_t const q = static_cast<int32_t>(std::min(quotient, static_cast<double>(SLOPE_LIMIT)));
            int32_t const negative = covariance >> 31;
            return (q ^ negative) - negative;
        }

        // ceil(WEIGHT_LIMIT * epsilon / (variance + epsilon)): from 1 to WEIGHT_LIMIT.
        int32_t weight(int32_t variance, uint32_t epsilon)
        {
            int32_t const divisor = variance + static_cast<int32_t>(epsilon);
            return static_cast<int32_t>(exact(WEIGHT_LIMIT * static_cast<int32_t>(epsilon) + divisor - 1) / exact(divisor));
        }

        // floor((sum + weights / 2) / weights) for sums within +-limit * weights.
        int32_t weighted_mean(int32_t sum, int32_t weights, int32_t limit)
        {
            double const shifted = exact(sum + weights / 2) + exact(limit) * exact(weights);
            return static_cast<int32_t>(shifted / exact(weights)) - limit;
        }

        // Mirrors a row of sums two columns past both ends.
        void mirror(int32_t* sums, std::size_t width)
        {
            sums[-1] = sums[1];
            sums[-2] = sums[2];
            sums[width] = sums[width - 2];
            sums[width + 1] = sums[width - 3];
        }

        // Sums over SIDE rows of G, G / 4 and (G / 4)^2, then for R-G and B-G of d, d / 4, G / 4 * d / 4 and (d / 4)^2,
        // in rows of `stride` ints.
        template<std::size_t SIDE>
        [[gnu::noinline]] void column_sums(std::array<uint16_t const*, SIDE> const& green,
                                           std::array<typename Box<SIDE>::Rows, 2> const& differences, std::size_t width,
                                           std::size_t stride, int32_t* __restrict__ sums)
        {
            for (std::size_t x = 0; x < width; ++x)
            {
                int32_t full = 0;
                int32_t quarters = 0;
                int32_t squares = 0;
                for (std::size_t k = 0; k < SIDE; ++k)
                {
                    int32_t const g = green[k][x];
                    full += g;
                    quarters += g >> 2;
                    squares += (g >> 2) * (g >> 2);
                }
                sums[x] = full;
                sums[stride + x] = quarters;
                sums[2 * stride + x] = squares;
            }
            for (std::size_t c = 0; c < 2; ++c)
            {
                int32_t* __restrict__ out = sums + (3 + 4 * c) * stride;
                for (std::size_t x = 0; x < width; ++x)
                {
                    int32_t total = 0;
                    int32_t quarters = 0;
                    int32_t products = 0;
                    int32_t squares = 0;
                    for (std::size_t k = 0; k < SIDE; ++k)
                    {
                        int32_t const d = differences[c][k][x];
                        total += d;
                        quarters += d >> 2;
                        products += (green[k][x] >> 2) * (d >> 2);
                        squares += (d >> 2) * (d >> 2);
                    }
                    out[x] = total;
                    out[stride + x] = quarters;
                    out[2 * stride + x] = products;
                    out[3 * stride + x] = squares;
                }
            }
        }

        // The fits of R-G and B-G on G in the windows centred on a row: a = cov(G, d) / (var(G) + eps) in 1 / 4096,
        // b = mean(d) - a * mean(G) and their weight. sums holds GUIDED_SUMS rows of width + 4.
        template<std::size_t SIDE>
        [[gnu::noinline]] void fit(std::array<uint16_t const*, SIDE> const& green,
                                   std::array<typename Box<SIDE>::Rows, 2> const& differences, std::size_t width,
                                   int32_t* __restrict__ sums, std::array<int16_t*, FITS> const& fits)
        {
            using B = Box<SIDE>;
            std::size_t const stride = width + 4;
            int32_t* const at = sums + 2;
            column_sums<SIDE>(green, differences, width, stride, at);
            for (std::size_t k = 0; k < GUIDED_SUMS; ++k)
            {
                mirror(at + k * stride, width);
            }
            for (std::size_t c = 0; c < 2; ++c)
            {
                int16_t* __restrict__ slopes = fits[3 * c];
                int16_t* __restrict__ offsets = fits[3 * c + 1];
                int16_t* __restrict__ weights = fits[3 * c + 2];
                int32_t const* const own = at + (3 + 4 * c) * stride;
                for (std::size_t x = 0; x < width; ++x)
                {
                    int32_t const* const column = at + x;
                    int32_t const greens = B::box(column);
                    int32_t const quarters = B::box(column + stride);
                    uint32_t const denominator = static_cast<uint32_t>(B::AREA * B::box(column + 2 * stride) - quarters * quarters)
                                                 + B::EPSILON;
                    int32_t const total = B::box(own + x);
                    int32_t const sum = B::box(own + stride + x);
                    int32_t const a = slope(B::AREA * B::box(own + 2 * stride + x) - quarters * sum, denominator);
                    slopes[x] = static_cast<int16_t>(a);
                    offsets[x] = static_cast<int16_t>(B::mean_of(total - ((a * greens + 2048) >> 12)));
                    weights[x] = static_cast<int16_t>(weight(B::AREA * B::box(own + 3 * stride + x) - sum * sum, B::EPSILON));
                }
            }
        }

        // R-G and B-G of a row from the fits of the windows around it: the weighted means of a and b, a times G plus b,
        // clipped to keep G plus them within [0, ONE].
        template<std::size_t SIDE>
        [[gnu::noinline]] void average(std::array<typename Box<SIDE>::Rows, FITS> const& fits, uint16_t const* __restrict__ green,
                                       std::size_t width, int32_t* __restrict__ sums, std::array<int16_t*, 2> const& out)
        {
            using B = Box<SIDE>;
            std::size_t const stride = width + 4;
            int32_t* const at = sums + 2;
            for (std::size_t c = 0; c < 2; ++c)
            {
                typename B::Rows const& slopes = fits[3 * c];
                typename B::Rows const& offsets = fits[3 * c + 1];
                typename B::Rows const& weights = fits[3 * c + 2];
                int32_t* __restrict__ weighted_slopes = at;
                int32_t* __restrict__ weighted_offsets = at + stride;
                int32_t* __restrict__ total = at + 2 * stride;
                for (std::size_t x = 0; x < width; ++x)
                {
                    int32_t s = 0;
                    int32_t o = 0;
                    int32_t w = 0;
                    for (std::size_t k = 0; k < SIDE; ++k)
                    {
                        s += weights[k][x] * slopes[k][x];
                        o += weights[k][x] * offsets[k][x];
                        w += weights[k][x];
                    }
                    weighted_slopes[x] = s;
                    weighted_offsets[x] = o;
                    total[x] = w;
                }
                for (std::size_t k = 0; k < 3; ++k)
                {
                    mirror(at + k * stride, width);
                }
                int16_t* __restrict__ filtered = out[c];
                for (std::size_t x = 0; x < width; ++x)
                {
                    int32_t const g = green[x];
                    int32_t const w = B::box(total + x);
                    int32_t const a = weighted_mean(B::box(weighted_slopes + x), w, SLOPE_LIMIT);
                    int32_t const d = ((a * g + 2048) >> 12) + weighted_mean(B::box(weighted_offsets + x), w, OFFSET_LIMIT);
                    filtered[x] = static_cast<int16_t>(std::clamp(g + d, 0, ONE) - g);
                }
            }
        }

        // Rows of G, R-G and B-G on their way through the guided filter, as Box describes.
        template<std::size_t SIDE>
        class Guided
        {
            using B = Box<SIDE>;
            static constexpr int ROWS = static_cast<int>(SIDE);

        public:
            Guided(std::size_t width, std::size_t max_width, std::vector<uint16_t>& greens, std::vector<int16_t>& differences,
                   std::vector<int32_t>& sums)
                : width_{width}
                , padded_{width + 2}
            {
                if (greens.size() < SIDE * max_width)
                {
                    greens.resize(SIDE * max_width);
                }
                // R-G and B-G as Median lays them out, the fits, then the output.
                std::size_t const values = SIDE * 2 * (max_width + 2) + SIDE * FITS * max_width + 2 * max_width;
                if (differences.size() < values)
                {
                    differences.resize(values);
                }
                if (sums.size() < GUIDED_SUMS * (max_width + 4))
                {
                    sums.resize(GUIDED_SUMS * (max_width + 4));
                }
                greens_ = greens.data();
                differences_ = differences.data();
                fits_ = differences_ + SIDE * 2 * padded_;
                out_ = fits_ + SIDE * FITS * width_;
                sums_ = sums.data();
            }

            // As Median::run.
            template<typename Produce, typename Emit>
            void run(uint32_t first, uint32_t last, Produce&& produce, Emit&& emit)
            {
                uint32_t y = first;
                for (int t = -B::LAG; y < last; ++t)
                {
                    produce(t, green(t), difference(t, 0), difference(t, 1));
                    if (t < 0)
                    {
                        continue;
                    }
                    std::array<uint16_t const*, SIDE> greens;
                    std::array<typename B::Rows, 2> differences;
                    for (int k = 0; k < ROWS; ++k)
                    {
                        std::size_t const i = static_cast<std::size_t>(k);
                        greens[i] = green(t - B::LAG + k);
                        differences[0][i] = difference(t - B::LAG + k, 0);
                        differences[1][i] = difference(t - B::LAG + k, 1);
                    }
                    std::array<int16_t*, FITS> fitted;
                    for (std::size_t k = 0; k < FITS; ++k)
                    {
                        fitted[k] = fit_row(t - B::RADIUS, k);
                    }
                    fit<SIDE>(greens, differences, width_, sums_, fitted);
                    if (t < B::LAG)
                    {
                        continue;
                    }
                    int const done = t - B::LAG;
                    std::array<typename B::Rows, FITS> fits;
                    for (std::size_t k = 0; k < FITS; ++k)
                    {
                        for (int j = 0; j < ROWS; ++j)
                        {
                            fits[k][static_cast<std::size_t>(j)] = fit_row(done - B::RADIUS + j, k);
                        }
                    }
                    average<SIDE>(fits, green(done), width_, sums_, {out_, out_ + width_});
                    emit(y, green(done), out_, out_ + width_);
                    ++y;
                }
            }

        private:
            uint16_t* green(int t)
            {
                return greens_ + slot(t, ROWS) * width_;
            }

            int16_t* difference(int t, std::size_t which)
            {
                return differences_ + (2 * slot(t, ROWS) + which) * padded_ + 1;
            }

            int16_t* fit_row(int t, std::size_t which)
            {
                return fits_ + (FITS * slot(t, ROWS) + which) * width_;
            }

            std::size_t width_;
            std::size_t padded_;
            uint16_t* greens_;
            int16_t* differences_;
            int16_t* fits_;
            int16_t* out_;
            int32_t* sums_;
        };

        // Rows interpolation leads the output by.
        int lag_of(Detail const& detail)
        {
            if (detail.false_colour == FalseColour::guided and detail.guided_window == GuidedWindow::three)
            {
                return Box<3>::LAG;
            }
            if (detail.false_colour == FalseColour::guided)
            {
                return Box<5>::LAG;
            }
            if (detail.false_colour == FalseColour::median)
            {
                return detail.median_passes;
            }
            return 0;
        }

        // Filters the rows from produce to emit as Median::run calls them, by the false colour filter of `detail`.
        template<typename Produce, typename Emit>
        void filter(Detail const& detail, std::size_t width, std::size_t max_width, std::vector<uint16_t>& greens,
                    std::vector<int16_t>& differences, std::vector<int32_t>& sums, uint32_t first, uint32_t last,
                    Produce&& produce, Emit&& emit)
        {
            if (detail.false_colour == FalseColour::guided and detail.guided_window == GuidedWindow::three)
            {
                Guided<3>{width, max_width, greens, differences, sums}.run(first, last, produce, emit);
                return;
            }
            if (detail.false_colour == FalseColour::guided)
            {
                Guided<5>{width, max_width, greens, differences, sums}.run(first, last, produce, emit);
                return;
            }
            Median{lag_of(detail), width, max_width, greens, differences}.run(first, last, produce, emit);
        }

        // Coefficients use 12 fractional bits. Copy them before writing outputs that may alias them.
        void mix(std::array<int16_t, 9> const& matrix, std::size_t count, uint16_t* __restrict__ red, uint16_t* __restrict__ green,
                 uint16_t* __restrict__ blue)
        {
            std::array<int16_t, 9> const m = matrix;
            auto row = [](int16_t a, int16_t b, int16_t c, int16_t r, int16_t g, int16_t bl)
            {
                constexpr int HALF = 1 << 11;
                int const sum = (HALF + a * r + b * g + c * bl) >> 12;
                return std::min(static_cast<uint16_t>(std::clamp(sum, 0, 0xFFFF)), static_cast<uint16_t>(ONE));
            };
            for (std::size_t i = 0; i < count; ++i)
            {
                int16_t const r = static_cast<int16_t>(red[i]);
                int16_t const g = static_cast<int16_t>(green[i]);
                int16_t const b = static_cast<int16_t>(blue[i]);
                red[i] = row(m[0], m[1], m[2], r, g, b);
                green[i] = row(m[3], m[4], m[5], r, g, b);
                blue[i] = row(m[6], m[7], m[8], r, g, b);
            }
        }

        // Each 8-byte store overlaps the next pixel pair by two bytes in either direction.
        void encode(std::array<uint16_t const*, 6> planes, uint8_t const* __restrict__ curve, std::size_t pairs, bool reverse,
                    uint8_t* __restrict__ out)
        {
            static_assert(std::endian::native == std::endian::little);
            uint8_t* at = out;
            std::ptrdiff_t step = 6;
            std::ptrdiff_t spare = 0;
            if (reverse)
            {
                std::swap_ranges(planes.begin(), planes.begin() + 3, planes.begin() + 3);
                at = out + 6 * (pairs - 1);
                step = -6;
                spare = 2;
            }
            auto put = [&](uint64_t pixels)
            {
                pixels <<= 8 * spare;
                std::memcpy(at - spare, &pixels, sizeof(pixels));
                at += step;
            };
            auto pixels_at = [&](std::size_t i)
            {
                uint64_t pixels = 0;
                for (std::size_t k = 0; k < planes.size(); ++k)
                {
                    pixels |= uint64_t{curve[planes[k][i]]} << (8 * k);
                }
                return pixels;
            };

            std::size_t i = 0;
            for (; i + 4 < pairs; i += 4)
            {
                std::array<uint64_t, 6> indices;
                for (std::size_t k = 0; k < planes.size(); ++k)
                {
                    std::memcpy(&indices[k], planes[k] + i, sizeof(uint64_t));
                }
                for (std::size_t j = 0; j < 4; ++j)
                {
                    uint64_t pixels = 0;
                    for (std::size_t k = 0; k < planes.size(); ++k)
                    {
                        pixels |= uint64_t{curve[(indices[k] >> (16 * j)) & 0xFFFF]} << (8 * k);
                    }
                    put(pixels);
                }
            }
            for (; i + 1 < pairs; ++i)
            {
                put(pixels_at(i));
            }
            uint64_t const pixels = pixels_at(i);
            std::memcpy(at, &pixels, 6);
        }

        // planes: the three bytes of the even column's pixel, then of the odd column's, in output order.
        void interleave(std::array<uint8_t const*, 6> const& planes, std::size_t pairs, bool reverse, uint8_t* __restrict__ out)
        {
            uint8_t const* e0 = planes[0];
            uint8_t const* e1 = planes[1];
            uint8_t const* e2 = planes[2];
            uint8_t const* o0 = planes[3];
            uint8_t const* o1 = planes[4];
            uint8_t const* o2 = planes[5];
            if (reverse)
            {
                for (std::size_t j = 0; j < pairs; ++j)
                {
                    std::size_t const i = pairs - 1 - j;
                    out[6 * j] = o0[i];
                    out[6 * j + 1] = o1[i];
                    out[6 * j + 2] = o2[i];
                    out[6 * j + 3] = e0[i];
                    out[6 * j + 4] = e1[i];
                    out[6 * j + 5] = e2[i];
                }
                return;
            }
            for (std::size_t i = 0; i < pairs; ++i)
            {
                out[6 * i] = e0[i];
                out[6 * i + 1] = e1[i];
                out[6 * i + 2] = e2[i];
                out[6 * i + 3] = o0[i];
                out[6 * i + 4] = o1[i];
                out[6 * i + 5] = o2[i];
            }
        }

        // Four table indices must fit in a 16-bit sum.
        template<bool clamp, typename Sample>
        void to_indices(Sample sample, std::size_t width, uint16_t white, uint16_t up, uint16_t down, uint16_t* __restrict__ line)
        {
            auto clamped = [&](std::size_t i)
            {
                uint16_t value = sample(i);
                if constexpr (clamp)
                {
                    value = std::min(value, white);
                }
                return value;
            };
            if (down == 0)
            {
                for (std::size_t i = 0; i < width; ++i)
                {
                    line[i] = static_cast<uint16_t>(clamped(i) * up);
                }
            }
            else
            {
                for (std::size_t i = 0; i < width; ++i)
                {
                    line[i] = static_cast<uint16_t>((clamped(i) * uint32_t{down}) >> 16);
                }
            }
            line[-1] = line[1];
            line[width] = line[width - 2];
        }

        template<typename Sample>
        void to_linear(Sample sample, std::size_t width, uint16_t even_black, uint16_t odd_black, uint16_t white, float even,
                       float odd, uint16_t* __restrict__ line)
        {
            for (std::size_t i = 0; i < width; i += 2)
            {
                float const a = static_cast<float>(std::clamp(sample(i), even_black, white) - even_black);
                float const b = static_cast<float>(std::clamp(sample(i + 1), odd_black, white) - odd_black);
                line[i] = static_cast<uint16_t>(std::min(static_cast<int>(a * even + 0.5f), ONE));
                line[i + 1] = static_cast<uint16_t>(std::min(static_cast<int>(b * odd + 0.5f), ONE));
            }
            line[-1] = line[1];
            line[width] = line[width - 2];
        }

        void neighbours(uint16_t const* __restrict__ line, std::size_t width, uint16_t* __restrict__ sums)
        {
            uint16_t const* const left = line - 1;
            for (std::size_t i = 0; i < width; ++i)
            {
                sums[i] = static_cast<uint16_t>(left[i] + line[i + 1] + 1);
            }
        }

        // The neighbour sums include one for rounding. The site mask is all ones at this row's red or blue columns.
        [[gnu::noinline]] void bilinear(uint16_t const* __restrict__ above, uint16_t const* __restrict__ line,
                                        uint16_t const* __restrict__ below, uint16_t const* __restrict__ sums_above,
                                        uint16_t const* __restrict__ sums, uint16_t const* __restrict__ sums_below,
                                        uint16_t const* __restrict__ sites, std::size_t width, uint16_t* __restrict__ own,
                                        uint16_t* __restrict__ green, uint16_t* __restrict__ other)
        {
            for (std::size_t x = 0; x < width; ++x)
            {
                uint16_t const vertical = static_cast<uint16_t>(above[x] + below[x] + 1);
                uint16_t const greens = static_cast<uint16_t>(sums[x] + vertical);
                uint16_t const corners = static_cast<uint16_t>(sums_above[x] + sums_below[x]);
                uint16_t const site = sites[x];
                uint16_t const rest = static_cast<uint16_t>(~site);
                own[x] = static_cast<uint16_t>((site & line[x]) | (rest & (sums[x] >> 1)));
                green[x] = static_cast<uint16_t>((site & (greens >> 2)) | (rest & line[x]));
                other[x] = static_cast<uint16_t>((site & (corners >> 2)) | (rest & (vertical >> 1)));
            }
        }

#if defined(__aarch64__)
        constexpr bool WIDE_LOADS = true;
#else
        constexpr bool WIDE_LOADS = false;
#endif

        template<bool reverse>
        void pack(std::array<uint16_t const*, 3> const& planes, std::array<uint8_t const*, 3> const& tables,
                  std::size_t width, uint8_t* __restrict__ out)
        {
            static_assert(std::endian::native == std::endian::little);
            uint8_t const* __restrict__ first = tables[0];
            uint8_t const* __restrict__ second = tables[1];
            uint8_t const* __restrict__ third = tables[2];
            std::array<uint16_t const* __restrict__, 3> const values{planes[0], planes[1], planes[2]};
            std::size_t x = 0;
            for (; x + 8 <= width; x += 8)
            {
                std::array<std::array<uint64_t, 2>, 3> words_of;
                if constexpr (WIDE_LOADS)
                {
                    for (std::size_t k = 0; k < 3; ++k)
                    {
                        std::memcpy(words_of[k].data(), values[k] + x, sizeof(words_of[k]));
                    }
                }
                auto index = [&](std::size_t k, std::size_t j) -> std::size_t
                {
                    if constexpr (WIDE_LOADS)
                    {
                        return (words_of[k][j / 4] >> (16 * (j % 4))) & 0xFFFF;
                    }
                    return values[k][x + j];
                };
                std::array<uint64_t, 3> words{};
                for (std::size_t j = 0; j < 8; ++j)
                {
                    uint64_t pixel = first[index(0, j)];
                    pixel |= uint64_t{second[index(1, j)]} << 8;
                    pixel |= uint64_t{third[index(2, j)]} << 16;
                    std::size_t slot = j;
                    if constexpr (reverse)
                    {
                        slot = 7 - j;
                    }
                    std::size_t const bit = 24 * slot;
                    words[bit / 64] |= pixel << (bit % 64);
                    if (bit % 64 > 40)
                    {
                        words[bit / 64 + 1] |= pixel >> (64 - bit % 64);
                    }
                }
                std::size_t at = 3 * x;
                if constexpr (reverse)
                {
                    at = 3 * (width - 8 - x);
                }
                std::memcpy(out + at, words.data(), sizeof(words));
            }
            for (; x < width; ++x)
            {
                std::size_t at = 3 * x;
                if constexpr (reverse)
                {
                    at = 3 * (width - 1 - x);
                }
                out[at] = first[planes[0][x]];
                out[at + 1] = second[planes[1][x]];
                out[at + 2] = third[planes[2][x]];
            }
        }

        // A quad index of a row of `quads`, at least 2, mirrored past both ends as often as needed.
        std::ptrdiff_t mirror_quad(std::ptrdiff_t q, std::ptrdiff_t quads)
        {
            std::ptrdiff_t const period = 2 * (quads - 1);
            q = std::abs(q) % period;
            if (q >= quads)
            {
                q = period - q;
            }
            return q;
        }

        int median3(int a, int b, int c)
        {
            return std::max(std::min(a, b), std::min(std::max(a, b), c));
        }

        uint8_t component(Transform const& t, std::size_t row, int a, int b, int c, int shift)
        {
            int const sum = t.matrix[3 * row] * a + t.matrix[3 * row + 1] * b + t.matrix[3 * row + 2] * c + t.offset[row] * (1 << shift);
            return static_cast<uint8_t>(std::clamp(sum >> (16 + shift), 0, 255));
        }
    }

    class Rows
    {
    public:
        Rows(Target target, Transform const& transform, uint32_t width, uint32_t height, std::span<uint8_t> out,
             uint8_t* scratch, bool quad)
            : target_{target}
            , transform_{transform}
            , width_{width}
            , height_{height}
            , out_{out.data()}
            , scratch_{scratch}
            , quad_{quad}
        {
        }

        uint8_t* line(uint32_t y) const
        {
            if (target_.output == Output::rgb or target_.output == Output::bgr)
            {
                return out_ + y * width_ * 3;
            }
            return scratch_ + (y & 1) * width_ * 3;
        }

        void finish(uint32_t y) const
        {
            if (target_.output == Output::rgb or target_.output == Output::bgr)
            {
                return;
            }
            Transform const& t = transform_;
            uint8_t const* const p = line(y);
            if (target_.output == Output::ycbcr422 and quad_)
            {
                quads(y);
                return;
            }
            if (target_.output == Output::ycbcr422)
            {
                uint8_t* const at = out_ + y * width_ * 2;
                for (std::size_t x = 0; x < width_; x += 2)
                {
                    uint8_t const* const q = p + 3 * x;
                    at[2 * x] = component(t, 0, q[0], q[1], q[2], 0);
                    at[2 * x + 1] = component(t, 1, q[0] + q[3], q[1] + q[4], q[2] + q[5], 1);
                    at[2 * x + 2] = component(t, 0, q[3], q[4], q[5], 0);
                    at[2 * x + 3] = component(t, 2, q[0] + q[3], q[1] + q[4], q[2] + q[5], 1);
                }
                return;
            }
            uint8_t* const luma = out_ + y * width_;
            for (std::size_t x = 0; x < width_; ++x)
            {
                luma[x] = component(t, 0, p[3 * x], p[3 * x + 1], p[3 * x + 2], 0);
            }
            if (y % 2 == 0)
            {
                return;
            }
            uint8_t const* const above = line(y - 1);
            uint8_t* const chroma = out_ + width_ * height_ + y / 2 * width_;
            for (std::size_t x = 0; x < width_; x += 2)
            {
                std::array<int, 3> sums;
                for (std::size_t k = 0; k < 3; ++k)
                {
                    sums[k] = p[3 * x + k] + p[3 * x + 3 + k] + above[3 * x + k] + above[3 * x + 3 + k];
                }
                chroma[x] = component(t, 1, sums[0], sums[1], sums[2], 2);
                chroma[x + 1] = component(t, 2, sums[0], sums[1], sums[2], 2);
            }
        }

        // Y'CbCr planes go through tables when each component depends on its own input only (full range, BT.601
        // limited range); a component of a sum of 2^shift equal values then equals the component of one.
        bool takes(Jpeg::Planes const& planes) const
        {
            std::array<int32_t, 9> const& m = transform_.matrix;
            bool const separable = m[1] == 0 and m[2] == 0 and m[3] == 0 and m[5] == 0 and m[6] == 0 and m[7] == 0;
            if (not separable or planes.plane[1] == nullptr or planes.shift_x != 1)
            {
                return false;
            }
            return (target_.output == Output::ycbcr422 and planes.shift_y == 0)
                   or (target_.output == Output::ycbcr420 and planes.shift_y == 1);
        }

        using Codes = std::array<std::array<uint8_t, 256>, 3>;

        Codes codes() const
        {
            Codes codes;
            for (int v = 0; v < 256; ++v)
            {
                std::size_t const i = static_cast<std::size_t>(v);
                codes[0][i] = component(transform_, 0, v, 0, 0, 0);
                codes[1][i] = component(transform_, 1, 0, v, 0, 0);
                codes[2][i] = component(transform_, 2, 0, 0, v, 0);
            }
            return codes;
        }

        // Output line y from planes line `row`.
        void from_planes(uint32_t y, uint32_t row, Jpeg::Planes const& planes, Codes const& codes) const
        {
            auto line = [&](std::size_t k) -> uint8_t const*
            {
                uint32_t at = row;
                if (k != 0)
                {
                    at >>= planes.shift_y;
                }
                return planes.plane[k] + std::size_t{at} * static_cast<std::size_t>(planes.stride[k]);
            };
            uint8_t const* const luma = line(0);
            uint8_t const* const cb = line(1);
            uint8_t const* const cr = line(2);
            if (target_.output == Output::ycbcr422)
            {
                uint8_t* const at = out_ + y * width_ * 2;
                for (std::size_t x = 0; x < width_; x += 2)
                {
                    at[2 * x] = codes[0][luma[x]];
                    at[2 * x + 1] = codes[1][cb[x / 2]];
                    at[2 * x + 2] = codes[0][luma[x + 1]];
                    at[2 * x + 3] = codes[2][cr[x / 2]];
                }
                return;
            }
            uint8_t* const out_luma = out_ + y * width_;
            for (std::size_t x = 0; x < width_; ++x)
            {
                out_luma[x] = codes[0][luma[x]];
            }
            if (y % 2 == 0)
            {
                return;
            }
            uint8_t* const chroma = out_ + width_ * height_ + y / 2 * width_;
            for (std::size_t x = 0; x < width_; x += 2)
            {
                chroma[x] = codes[1][cb[x / 2]];
                chroma[x + 1] = codes[2][cr[x / 2]];
            }
        }

    private:
        // FalseColour::quad: luma per pixel, Cb and Cr per 2 x 2 quad once its lower row is in, filtered along the row
        // by a median of 3 then [1 2 1] over quads mirrored past the edges. A last row alone pairs with itself.
        void quads(uint32_t y) const
        {
            Transform const& t = transform_;
            uint8_t const* const p = line(y);
            uint8_t* const at = out_ + y * width_ * 2;
            for (std::size_t x = 0; x < width_; ++x)
            {
                at[2 * x] = component(t, 0, p[3 * x], p[3 * x + 1], p[3 * x + 2], 0);
            }
            bool const alone = y + 1 == height_;
            if (y % 2 == 0 and not alone)
            {
                return;
            }
            uint8_t const* above = p;
            uint8_t* top = at;
            if (y % 2 == 1)
            {
                above = line(y - 1);
                top = at - width_ * 2;
            }
            std::ptrdiff_t const quads = static_cast<std::ptrdiff_t>(width_ / 2);
            auto raw = [&](std::ptrdiff_t q)
            {
                std::size_t const x = 6 * static_cast<std::size_t>(mirror_quad(q, quads));
                std::array<int, 3> sums;
                for (std::size_t k = 0; k < 3; ++k)
                {
                    sums[k] = p[x + k] + p[x + 3 + k] + above[x + k] + above[x + 3 + k];
                }
                std::array<int, 2> cbcr;
                for (std::size_t c = 0; c < 2; ++c)
                {
                    std::size_t const row = 3 * (c + 1);
                    cbcr[c] = t.matrix[row] * sums[0] + t.matrix[row + 1] * sums[1] + t.matrix[row + 2] * sums[2];
                }
                return cbcr;
            };
            std::array<std::array<int, 2>, 5> r{raw(-2), raw(-1), raw(0), raw(1), raw(2)};
            for (std::ptrdiff_t q = 0; q < quads; ++q)
            {
                for (std::size_t c = 0; c < 2; ++c)
                {
                    int const filtered = median3(r[0][c], r[1][c], r[2][c]) + 2 * median3(r[1][c], r[2][c], r[3][c])
                                         + median3(r[2][c], r[3][c], r[4][c]);
                    uint8_t const code = static_cast<uint8_t>(std::clamp((filtered + t.offset[c + 1] * 16) >> 20, 0, 255));
                    std::size_t const byte = 4 * static_cast<std::size_t>(q) + 1 + 2 * c;
                    at[byte] = code;
                    top[byte] = code;
                }
                std::ranges::rotate(r, r.begin() + 1);
                r[4] = raw(q + 3);
            }
        }

        Target target_;
        Transform transform_;
        std::size_t width_;
        std::size_t height_;
        uint8_t* out_;
        uint8_t* scratch_;
        bool quad_;
    };

    namespace
    {
        void convert_yuv(Frame const& frame, Format format, Settings const& settings, Rows const& rows, uint32_t first,
                         uint32_t last)
        {
            Encoding encoding = Encoding::bt601;
            if (format.full_range)
            {
                encoding = Encoding::jfif;
            }
            Transform const t = transform(encoding, Encoding::rgb);
            std::size_t y_at = 0;
            if (format.layout == Layout::uyvy)
            {
                y_at = 1;
            }
            std::size_t red = 0;
            std::size_t blue = 2;
            if (settings.pixel_format == pfnc::BGR8)
            {
                std::swap(red, blue);
            }
            std::size_t const width = frame.width;
            std::size_t const stride = line_bytes(format, frame.width) + frame.padding_x;
            for (uint32_t y = first; y < last; ++y)
            {
                uint32_t row = y;
                if (settings.reverse_y)
                {
                    row = frame.height - 1 - y;
                }
                uint8_t const* const in = frame.buffer.data() + row * stride;
                uint8_t* const line = rows.line(y);
                for (std::size_t x = 0; x < width; x += 2)
                {
                    uint8_t const* const pair = in + 2 * x;
                    int const cb = pair[1 - y_at];
                    int const cr = pair[3 - y_at];
                    for (std::size_t k = 0; k < 2; ++k)
                    {
                        int const luma = pair[2 * k + y_at];
                        std::size_t at = x + k;
                        if (settings.reverse_x)
                        {
                            at = width - 1 - at;
                        }
                        uint8_t* const pixel = line + 3 * at;
                        pixel[red] = component(t, 0, luma, cb, cr, 0);
                        pixel[1] = component(t, 1, luma, cb, cr, 0);
                        pixel[blue] = component(t, 2, luma, cb, cr, 0);
                    }
                }
                rows.finish(y);
            }
        }
    }

    Plan::Plan(Settings const& settings, Depth depth)
        : settings_{settings}
        , depth_{depth}
    {
        static_assert(std::tuple_size_v<decltype(curve_)> == ONE + 1);
        Scaling const scaling = scaling_of(settings, depth);
        black_ = scaling.black;
        white_ = scaling.white;
        up_ = static_cast<uint16_t>(scaling.up);
        down_ = static_cast<uint16_t>(scaling.down);
        factors_ = scaling.factors;
        matrix_ = scaling.matrix;

        Detail const& detail = settings.detail;
        bool const linear = settings.matrix != IDENTITY or detail.false_colour != FalseColour::none;
        if (detail.interpolation == Interpolation::malvar and not linear and plain(settings))
        {
            return;
        }
        curve_ = tabulate(settings.curve, gamma_index(settings.gamma));
        if (encoded(detail.interpolation) and settings.matrix == IDENTITY)
        {
            std::array<uint8_t, ONE + 1> const codes = curve_;
            std::array<uint16_t, ONE + 1> const& decode = srgb_tables().decode;
            for (std::size_t i = 0; i < curve_.size(); ++i)
            {
                curve_[i] = codes[decode[i]];
            }
        }
        if (detail.interpolation != Interpolation::bilinear or linear)
        {
            return;
        }
        for (std::size_t channel = 0; channel < codes_.size(); ++channel)
        {
            for (std::size_t i = 0; i < codes_[channel].size(); ++i)
            {
                float sample = static_cast<float>(i) / static_cast<float>(up_);
                if (int const right = scaling.right; right > 0)
                {
                    int const low = static_cast<int>(i) << right;
                    sample = static_cast<float>(std::min(low + (1 << (right - 1)), white_));
                    if (low <= black_[channel])
                    {
                        sample = static_cast<float>(black_[channel]);
                    }
                }
                float const above_black = std::max(sample - static_cast<float>(black_[channel]), 0.0f);
                int const value = std::min(static_cast<int>(above_black * factors_[channel] + 0.5f), ONE);
                codes_[channel][i] = curve_[static_cast<std::size_t>(value)];
            }
        }
    }

    Settings const& Plan::settings() const
    {
        return settings_;
    }

    Depth Plan::depth() const
    {
        return depth_;
    }

    Demosaic::Demosaic(uint32_t max_width)
        : max_width_{max_width}
        , samples_(max_width)
        , rows_(5 * 2 * (std::size_t{max_width} / 2 + 2))
        , lines_(3 * (std::size_t{max_width} + 2) + 3 * std::size_t{max_width})
        , linear_(6 * (std::size_t{max_width} / 2))
        , planes_(6 * (std::size_t{max_width} / 2))
        , sites_(std::size_t{max_width} + 1)
        , codes_(2 * 3 * std::size_t{max_width})
    {
        for (std::size_t x = 0; x < sites_.size(); x += 2)
        {
            sites_[x] = 0xFFFF;
        }
    }

    Demosaic::Demosaic(Demosaic&& other) noexcept = default;
    Demosaic& Demosaic::operator=(Demosaic&& other) noexcept = default;
    Demosaic::~Demosaic() = default;

    result<void> Demosaic::convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out)
    {
        auto format = image_format(frame);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        if (plan_.depth() != format->depth or plan_.settings() != settings)
        {
            plan_ = Plan{settings, format->depth};
        }
        return convert(frame, plan_, out, 0, frame.height);
    }

    result<void> Demosaic::convert(Frame const& frame, Plan const& plan, std::span<uint8_t> out, uint32_t first,
                                   uint32_t last)
    {
        assert(first <= last and last <= frame.height);
        Settings const& settings = plan.settings_;

        auto admitted = admit(frame, settings);
        if (not admitted)
        {
            return std::unexpected(admitted.error());
        }
        Format const format = admitted->format;
        Target const target = admitted->target;
        bool const ycbcr = target.output == Output::ycbcr422 or target.output == Output::ycbcr420;
        if (out.size() < admitted->bytes or (ycbcr and admitted->width > max_width_))
        {
            return make_unexpected(Errc::out_of_range);
        }
        Encoding source = Encoding::rgb;
        if (format.layout == Layout::jpeg)
        {
            source = Encoding::jfif;
        }
        bool const quad = settings.detail.false_colour == FalseColour::quad and format.layout == Layout::bayer;
        Rows const rows{target, transform(source, target.encoding), admitted->width, admitted->height, out, codes_.data(), quad};
        if (format.layout == Layout::jpeg)
        {
            assert(first == 0 and last == frame.height);
            return convert_jpeg(frame, settings, rows, out);
        }
        assert(target.output != Output::ycbcr420 or (first % 2 == 0 and last % 2 == 0));
        assert(not quad or (first % 2 == 0 and (last % 2 == 0 or last == frame.height)));
        if (frame.width % 2 != 0)
        {
            return make_unexpected(Errc::out_of_range);
        }
        if (format.layout == Layout::yuyv or format.layout == Layout::uyvy)
        {
            convert_yuv(frame, format, settings, rows, first, last);
            return {};
        }
        if (format.layout == Layout::rgb or format.layout == Layout::bgr)
        {
            convert_rgb(frame, format, plan, rows, first, last);
            return {};
        }
        if (format.layout != Layout::bayer or settings.detail.interpolation == Interpolation::directional
            or settings.detail.interpolation == Interpolation::malvar_quad)
        {
            return make_unexpected(Errc::not_implemented);
        }
        std::size_t const width = frame.width;
        int const height = static_cast<int>(frame.height);
        if (width < 4 or width > max_width_ or frame.height < 3)
        {
            return make_unexpected(Errc::out_of_range);
        }
        assert(format.depth == plan.depth_);
        if (first == last)
        {
            return {};
        }

        bool const mixing = settings.matrix != IDENTITY;
        if (settings.detail.interpolation == Interpolation::bilinear)
        {
            convert_bilinear(frame, format, plan, rows, first, last);
            return {};
        }
        if (settings.detail.interpolation == Interpolation::gbtf or settings.detail.interpolation == Interpolation::mlri)
        {
            convert_gbtf(frame, format, plan, rows, first, last);
            return {};
        }

        std::size_t const pairs = width / 2;
        std::size_t const stride = line_bytes(format, frame.width) + frame.padding_x;
        std::array<int, 3> const& black = plan.black_;
        int const white = plan.white_;
        std::array<float, 3> const& factors = plan.factors_;
        bool const direct = not mixing and plain(settings);
        uint8_t const* curve = plan.curve_.data();

        std::size_t const half_stride = max_width_ / 2 + 2;
        auto half = [&](int y, int column) -> int16_t*
        {
            std::size_t const slot = static_cast<std::size_t>((y % 5 + 5) % 5);
            return rows_.data() + (2 * slot + static_cast<std::size_t>(column)) * half_stride + 1;
        };
        auto load = [&](int y)
        {
            int const row = reflect(y, height);
            unpack(format.depth, frame.buffer.data() + static_cast<std::size_t>(row) * stride, width, samples_.data());
            int const red_row = (row & 1) ^ format.red_y;
            std::size_t const even = format.red_x + red_row;
            std::size_t const odd = (1 ^ format.red_x) + red_row;
            scale(samples_.data(), pairs, black[even], black[odd], white, factors[even], factors[odd], half(y, 0), half(y, 1));
        };

        int step = 1;
        int row = static_cast<int>(first);
        if (settings.reverse_y)
        {
            step = -1;
            row = height - 1 - row;
        }
        if (settings.detail.false_colour != FalseColour::none)
        {
            int const lag = lag_of(settings.detail);
            filter(settings.detail, width, max_width_, greens_, differences_, sums_, first, last,
                   [&](int t, uint16_t* green, int16_t* red_green, int16_t* blue_green)
            {
                int const at = row + t * step;
                if (t == -lag)
                {
                    for (int k = -2; k <= 2; ++k)
                    {
                        load(at + k);
                    }
                }
                else
                {
                    load(at + 2 * step);
                }
                Window window;
                for (int k = 0; k < 5; ++k)
                {
                    window[k] = {half(at - 2 + k, 0), half(at - 2 + k, 1)};
                }
                int const blue_row = (at & 1) ^ format.red_y;
                int const colour = format.red_x ^ blue_row;
                interpolate(window, colour, pairs, linear_.data());
                split(linear_.data(), colour, blue_row, pairs, green, red_green, blue_green);
            }, [&](uint32_t y, uint16_t* green, int16_t const* red_green, int16_t const* blue_green)
            {
                emit(plan, rows, y, width, green, red_green, blue_green);
            });
            return {};
        }

        for (int k = -2; k <= 2; ++k)
        {
            load(row + k);
        }
        for (uint32_t y = first; y < last; ++y)
        {
            if (y != first)
            {
                row += step;
                load(row + 2 * step);
            }
            Window window;
            for (int k = 0; k < 5; ++k)
            {
                window[k] = {half(row - 2 + k, 0), half(row - 2 + k, 1)};
            }
            int const blue_row = (row & 1) ^ format.red_y;
            int const colour = format.red_x ^ blue_row;
            // Planes hold the even pixel's channels in output order, then the odd pixel's. A row's own colour is red or
            // blue.
            bool const own_first = (blue_row == 1) == (settings.pixel_format == pfnc::BGR8);
            std::array<std::size_t, 6> order;
            for (int pixel = 0; pixel < 2; ++pixel)
            {
                std::size_t site = 3;
                if (pixel == colour)
                {
                    site = 0;
                }
                for (std::size_t k = 0; k < 3; ++k)
                {
                    std::size_t channel = k;
                    if (not own_first)
                    {
                        channel = 2 - k;
                    }
                    order[static_cast<std::size_t>(3 * pixel) + k] = (site + channel) * pairs;
                }
            }
            auto planes_of = [&](auto const* planes)
            {
                std::array<decltype(planes), 6> ordered;
                for (std::size_t k = 0; k < order.size(); ++k)
                {
                    ordered[k] = planes + order[k];
                }
                return ordered;
            };

            uint8_t* const line = rows.line(y);
            if (direct)
            {
                interpolate(window, colour, pairs, planes_.data());
                interleave(planes_of(planes_.data()), pairs, settings.reverse_x, line);
                rows.finish(y);
                continue;
            }
            interpolate(window, colour, pairs, linear_.data());
            if (mixing)
            {
                for (uint16_t* own : {linear_.data(), linear_.data() + 3 * pairs})
                {
                    uint16_t* red = own;
                    uint16_t* blue = own + 2 * pairs;
                    if (blue_row == 1)
                    {
                        std::swap(red, blue);
                    }
                    mix(plan.matrix_, pairs, red, own + pairs, blue);
                }
            }
            encode(planes_of(linear_.data()), curve, pairs, settings.reverse_x, line);
            rows.finish(y);
        }
        return {};
    }

    void Demosaic::convert_bilinear(Frame const& frame, Format format, Plan const& plan, Rows const& rows, uint32_t first,
                                    uint32_t last)
    {
        Settings const& settings = plan.settings_;
        std::size_t const width = frame.width;
        int const height = static_cast<int>(frame.height);
        std::size_t const stride = line_bytes(format, frame.width) + frame.padding_x;
        uint16_t const white = static_cast<uint16_t>(plan.white_);
        bool const mixing = settings.matrix != IDENTITY;
        bool const filtering = settings.detail.false_colour != FalseColour::none;
        int const lag = lag_of(settings.detail);
        uint16_t const full = static_cast<uint16_t>(full_scale(format.depth));
        std::size_t const padded = max_width_ + 2;
        auto slot = [](int y)
        {
            return static_cast<std::size_t>((y % 3 + 3) % 3);
        };
        auto indices = [&](int y)
        {
            return lines_.data() + slot(y) * padded + 1;
        };
        auto sums = [&](int y)
        {
            return lines_.data() + 3 * padded + slot(y) * max_width_;
        };
        auto load = [&](int y)
        {
            int const row = reflect(y, height);
            uint16_t* const line = indices(y);
            uint8_t const* const bytes = frame.buffer.data() + static_cast<std::size_t>(row) * stride;
            int const red_row = (row & 1) ^ format.red_y;
            std::size_t const even_channel = static_cast<std::size_t>(format.red_x + red_row);
            std::size_t const odd_channel = static_cast<std::size_t>((1 ^ format.red_x) + red_row);
            float const even = plan.factors_[even_channel];
            float const odd = plan.factors_[odd_channel];
            auto convert = [&](auto sample)
            {
                if (mixing or filtering)
                {
                    to_linear(sample, width, static_cast<uint16_t>(plan.black_[even_channel]),
                              static_cast<uint16_t>(plan.black_[odd_channel]), white, even, odd, line);
                    return;
                }
                if (white < full)
                {
                    to_indices<true>(sample, width, white, plan.up_, plan.down_, line);
                    return;
                }
                to_indices<false>(sample, width, white, plan.up_, plan.down_, line);
            };
            if (format.depth == Depth::bits10 or format.depth == Depth::bits12 or format.depth == Depth::bits16)
            {
                static_assert(std::endian::native == std::endian::little);
                convert([bytes, full](std::size_t i)
                {
                    uint16_t sample;
                    std::memcpy(&sample, bytes + 2 * i, sizeof(sample));
                    return static_cast<uint16_t>(sample & full);
                });
            }
            else
            {
                unpack(format.depth, bytes, width, samples_.data());
                uint16_t const* const samples = samples_.data();
                convert([samples](std::size_t i) { return samples[i]; });
            }
            neighbours(line, width, sums(y));
        };

        int step = 1;
        int row = static_cast<int>(first);
        if (settings.reverse_y)
        {
            step = -1;
            row = height - 1 - row;
        }
        uint16_t* const own = linear_.data();
        uint16_t* const green = own + width;
        uint16_t* const other = green + width;
        if (filtering)
        {
            filter(settings.detail, width, max_width_, greens_, differences_, sums_, first, last,
                   [&](int t, uint16_t* filtered_green, int16_t* red_green, int16_t* blue_green)
            {
                int const at = row + t * step;
                if (t == -lag)
                {
                    for (int k = -1; k <= 1; ++k)
                    {
                        load(at + k);
                    }
                }
                else
                {
                    load(at + step);
                }
                int const blue_row = (at & 1) ^ format.red_y;
                uint16_t const* const sites = sites_.data() + (format.red_x ^ blue_row);
                bilinear(indices(at - 1), indices(at), indices(at + 1), sums(at - 1), sums(at), sums(at + 1), sites, width, own,
                         filtered_green, other);
                if (blue_row == 1)
                {
                    subtract(other, filtered_green, own, width, red_green, blue_green);
                    return;
                }
                subtract(own, filtered_green, other, width, red_green, blue_green);
            }, [&](uint32_t y, uint16_t* filtered_green, int16_t const* red_green, int16_t const* blue_green)
            {
                emit(plan, rows, y, width, filtered_green, red_green, blue_green);
            });
            return;
        }
        for (int k = -1; k <= 1; ++k)
        {
            load(row + k);
        }
        for (uint32_t y = first; y < last; ++y)
        {
            if (y != first)
            {
                row += step;
                load(row + step);
            }
            int const blue_row = (row & 1) ^ format.red_y;
            uint16_t const* const sites = sites_.data() + (format.red_x ^ blue_row);
            bilinear(indices(row - 1), indices(row), indices(row + 1), sums(row - 1), sums(row), sums(row + 1), sites, width,
                     own, green, other);

            std::array<uint16_t*, 3> rgb{own, green, other};
            if (blue_row == 1)
            {
                std::swap(rgb[0], rgb[2]);
            }
            std::array<uint16_t const*, 3> planes{rgb[0], rgb[1], rgb[2]};
            std::array<uint8_t const*, 3> tables{plan.codes_[0].data(), plan.codes_[1].data(), plan.codes_[2].data()};
            if (mixing)
            {
                mix(plan.matrix_, width, rgb[0], rgb[1], rgb[2]);
                tables.fill(plan.curve_.data());
            }
            if (settings.pixel_format == pfnc::BGR8)
            {
                std::swap(planes[0], planes[2]);
                std::swap(tables[0], tables[2]);
            }
            uint8_t* const line = rows.line(y);
            if (settings.reverse_x)
            {
                pack<true>(planes, tables, width, line);
            }
            else
            {
                pack<false>(planes, tables, width, line);
            }
            rows.finish(y);
        }
    }

    void Demosaic::convert_gbtf(Frame const& frame, Format format, Plan const& plan, Rows const& rows, uint32_t first,
                                uint32_t last)
    {
        if (not gbtf_)
        {
            gbtf_ = std::make_unique<Gbtf>(max_width_);
        }
        Settings const& settings = plan.settings_;
        std::size_t const width = frame.width;
        int const height = static_cast<int>(frame.height);
        int const strip = static_cast<int>(Gbtf::STRIP);
        int const lag = lag_of(settings.detail);
        int step = 1;
        int row = static_cast<int>(first);
        if (settings.reverse_y)
        {
            step = -1;
            row = height - 1 - row;
        }
        uint16_t* const red = linear_.data();
        uint16_t* const blue = red + width;
        int low = 0; // the interpolated image rows
        int high = 0;
        filter(settings.detail, width, max_width_, greens_, differences_, sums_, first, last,
               [&](int t, uint16_t* green, int16_t* red_green, int16_t* blue_green)
        {
            int const at = reflect(row + t * step, height);
            if (at < low or at >= high)
            {
                // Rows mirrored past the image's edges come back at most `lag` rows.
                if (step > 0)
                {
                    low = std::max(at - lag, 0);
                    high = std::min(low + strip, height);
                }
                else
                {
                    high = std::min(at + lag + 1, height);
                    low = std::max(high - strip, 0);
                }
                gbtf_->interpolate(frame, format, plan.black_, plan.white_, plan.factors_,
                                   settings.detail.interpolation, static_cast<uint32_t>(low), static_cast<uint32_t>(high));
            }
            gbtf_->colours(static_cast<uint32_t>(at), red, green, blue);
            subtract(red, green, blue, width, red_green, blue_green);
        }, [&](uint32_t y, uint16_t* green, int16_t const* red_green, int16_t const* blue_green)
        {
            emit(plan, rows, y, width, green, red_green, blue_green);
        });
    }

    void Demosaic::emit(Plan const& plan, Rows const& rows, uint32_t y, std::size_t width, uint16_t* green,
                        int16_t const* red_green, int16_t const* blue_green)
    {
        Settings const& settings = plan.settings_;
        uint16_t* const red = linear_.data();
        uint16_t* const blue = red + width;
        join(green, red_green, width, red);
        join(green, blue_green, width, blue);
        if (settings.matrix != IDENTITY)
        {
            if (encoded(settings.detail.interpolation))
            {
                std::array<uint16_t, ONE + 1> const& decode = srgb_tables().decode;
                for (std::size_t x = 0; x < width; ++x)
                {
                    red[x] = decode[red[x]];
                    green[x] = decode[green[x]];
                    blue[x] = decode[blue[x]];
                }
            }
            mix(plan.matrix_, width, red, green, blue);
        }
        std::array<uint16_t const*, 3> planes{red, green, blue};
        if (settings.pixel_format == pfnc::BGR8)
        {
            std::swap(planes[0], planes[2]);
        }
        std::array<uint8_t const*, 3> const tables{plan.curve_.data(), plan.curve_.data(), plan.curve_.data()};
        if (settings.reverse_x)
        {
            pack<true>(planes, tables, width, rows.line(y));
        }
        else
        {
            pack<false>(planes, tables, width, rows.line(y));
        }
        rows.finish(y);
    }

    result<void> Demosaic::convert_jpeg(Frame const& frame, Settings const& settings, Rows const& rows, std::span<uint8_t> out)
    {
        if (not jpeg_)
        {
            jpeg_ = std::make_unique<Jpeg>();
        }
        if (settings.pixel_format == pfnc::RGB8 or settings.pixel_format == pfnc::BGR8)
        {
            return jpeg_->decode(frame, settings, out);
        }
        if (auto decoded = jpeg_->decode(frame, settings); not decoded)
        {
            return decoded;
        }
        Jpeg::Planes const planes = jpeg_->planes();
        uint32_t const height = scaled(frame.height, settings.scale);
        bool const mirrored = settings.reverse_x or (settings.reverse_y and planes.shift_y != 0);
        if (not mirrored and rows.takes(planes))
        {
            Rows::Codes const codes = rows.codes();
            for (uint32_t y = 0; y < height; ++y)
            {
                uint32_t row = y;
                if (settings.reverse_y)
                {
                    row = height - 1 - y;
                }
                rows.from_planes(y, row, planes, codes);
            }
            return {};
        }
        for (uint32_t y = 0; y < height; ++y)
        {
            uint32_t row = y;
            if (settings.reverse_y)
            {
                row = height - 1 - y;
            }
            jpeg_->row(row, settings.reverse_x, rows.line(y));
            rows.finish(y);
        }
        return {};
    }

    void Demosaic::convert_rgb(Frame const& frame, Format format, Plan const& plan, Rows const& rows, uint32_t first,
                               uint32_t last)
    {
        Settings const& settings = plan.settings_;
        bool const mixing = settings.matrix != IDENTITY;
        bool const direct = not mixing and plain(settings);
        std::size_t const width = frame.width;
        std::size_t const stride = line_bytes(format, frame.width) + frame.padding_x;
        std::size_t red = 0;
        std::size_t blue = 2;
        if (format.layout == Layout::bgr)
        {
            std::swap(red, blue);
        }
        std::size_t out_red = 0;
        std::size_t out_blue = 2;
        if (settings.pixel_format == pfnc::BGR8)
        {
            std::swap(out_red, out_blue);
        }
        for (uint32_t y = first; y < last; ++y)
        {
            uint32_t row = y;
            if (settings.reverse_y)
            {
                row = frame.height - 1 - y;
            }
            uint8_t const* const in = frame.buffer.data() + row * stride;
            uint8_t* const line = rows.line(y);
            for (std::size_t x = 0; x < width; ++x)
            {
                uint8_t const* const source = in + 3 * x;
                std::array<uint16_t, 3> values{source[red], source[1], source[blue]};
                for (std::size_t c = 0; c < 3; ++c)
                {
                    int const a = std::clamp<int>(values[c], plan.black_[c], plan.white_) - plan.black_[c];
                    values[c] = static_cast<uint16_t>(std::min(static_cast<int>(static_cast<float>(a) * plan.factors_[c] + 0.5f), ONE));
                }
                std::array<uint8_t, 3> codes;
                if (direct)
                {
                    for (std::size_t c = 0; c < 3; ++c)
                    {
                        codes[c] = static_cast<uint8_t>((4 * values[c] + 32) >> 6);
                    }
                }
                else
                {
                    if (mixing)
                    {
                        mix(plan.matrix_, 1, &values[0], &values[1], &values[2]);
                    }
                    for (std::size_t c = 0; c < 3; ++c)
                    {
                        codes[c] = plan.curve_[values[c]];
                    }
                }
                std::size_t at = x;
                if (settings.reverse_x)
                {
                    at = width - 1 - x;
                }
                uint8_t* const pixel = line + 3 * at;
                pixel[out_red] = codes[0];
                pixel[1] = codes[1];
                pixel[out_blue] = codes[2];
            }
            rows.finish(y);
        }
    }
}
