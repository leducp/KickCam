#include "kickcam/processing/Demosaic.h"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstring>
#include <utility>

#include "kickcam/processing/Format.h"

namespace kickcam::processing
{
    namespace
    {
        // __restrict__, not __restrict: Apple Clang 21 drops the latter from C++ parameters, and its vectorised loops then
        // check aliasing at run time, on every row.

        // Samples are scaled to 0..ONE, ONE being 255 out. Its 4 fraction bits keep the sRGB curve from banding in the
        // shadows, where one 8-bit code spans 1/3300 of the range.
        constexpr int ONE = 4080;

        // The five rows centred on the one interpolated, each split into its even and odd columns. Each half has one
        // more sample on both ends, mirrored about the image edge, which keeps the Bayer phase.
        using Window = std::array<std::array<int16_t const*, 2>, 5>;

        int reflect(int i, int size)
        {
            if (i < 0)
            {
                return -i;
            }
            if (i >= size)
            {
                return 2 * (size - 1) - i;
            }
            return i;
        }

        void scale(uint16_t const* samples, std::size_t pairs, int black, int white, float even_factor, float odd_factor,
                   int16_t* even, int16_t* odd)
        {
            for (std::size_t i = 0; i < pairs; ++i)
            {
                int const a = std::clamp<int>(samples[2 * i], black, white) - black;
                int const b = std::clamp<int>(samples[2 * i + 1], black, white) - black;
                even[i] = static_cast<int16_t>(std::min(static_cast<int>(static_cast<float>(a) * even_factor + 0.5f), ONE));
                odd[i] = static_cast<int16_t>(std::min(static_cast<int>(static_cast<float>(b) * odd_factor + 0.5f), ONE));
            }
            std::size_t const last = pairs - 1;
            even[-1] = even[1];
            odd[-1] = odd[0];
            even[pairs] = even[last];
            odd[pairs] = odd[last - 1];
        }

        // From quarters of a sample. Only Malvar-He-Cutler's sums leave [0, ONE]. Clamped as int16, Clang stays in
        // 16-bit lanes.
        template<bool clamp>
        void put(int16_t quarters, uint8_t& code)
        {
            int16_t value = static_cast<int16_t>((quarters + 32) >> 6);
            if constexpr (clamp)
            {
                value = std::clamp<int16_t>(value, 0, 255);
            }
            code = static_cast<uint8_t>(value);
        }

        template<bool clamp>
        void put(int16_t quarters, uint16_t& linear)
        {
            int16_t value = static_cast<int16_t>((quarters + 2) >> 2);
            if constexpr (clamp)
            {
                value = std::clamp<int16_t>(value, 0, ONE);
            }
            linear = static_cast<uint16_t>(value);
        }

        // Writes six planes of `pairs` values: the own colour, green and the other colour at the row's red or blue
        // sites, then the same at its green sites. The sums are bilinear, plus with `gradients` Malvar, He and Cutler's
        // corrections, the same colour's Laplacian times 1/2, 3/4 and 5/8, halved before it could overflow. All stay
        // within 7 * ONE quarters: int16 lanes.
        // Clang vectorises the loop only with one __restrict__ parameter per plane and the kernel out of line.
        template<bool gradients, typename T>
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
            // The left neighbour of a red or blue site in the green half, and of a green site in the other half.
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
                if constexpr (gradients)
                {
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
                }
                put<gradients>(4 * c[i], c_own[i]);
                put<gradients>(greens, c_green[i]);
                put<gradients>(others, c_other[i]);
                put<gradients>(across, g_own[i]);
                put<gradients>(4 * g[i], g_green[i]);
                put<gradients>(along, g_other[i]);
            }
        }

        template<bool gradients, typename T>
        void interpolate(Window const& rows, int colour, std::size_t pairs, T* planes)
        {
            interpolate<gradients>(rows, colour, pairs, planes, planes + pairs, planes + 2 * pairs, planes + 3 * pairs,
                                   planes + 4 * pairs, planes + 5 * pairs);
        }

        // In place, clamped to [0, ONE]. Coefficients have 12 fraction bits; as int16, like the values, the products
        // compile to widening 16-bit multiplies, and the clamp through uint16 to a saturating narrow. Local coefficients:
        // the outputs could alias the caller's.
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

        // As interleave, through the curve. The lookups leave nothing to vectorise: each pixel pair goes out as one
        // 8-byte word whose two spare bytes land on the pair written next, forwards or backwards, and indices are read
        // four at a time.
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

        // The code of each value from 0 to ONE.
        void tabulate(Curve curve, uint8_t* codes)
        {
            for (int i = 0; i <= ONE; ++i)
            {
                double const linear = static_cast<double>(i) / ONE;
                double encoded = linear;
                if (curve == Curve::srgb)
                {
                    encoded = 12.92 * linear;
                    if (linear > 0.0031308)
                    {
                        encoded = 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
                    }
                }
                codes[i] = static_cast<uint8_t>(std::lround(encoded * 255.0));
            }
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

        // Fast quality: samples to indices of the plan's tables, under 4096 so that sums of four fit 16 bits. With `clamp`,
        // clamped to white (SSE2 has no unsigned 16-bit min: five instructions). Then times `up`, or with `down` times
        // down / 65536: a variable shift compiles to 32-bit lanes. `sample(i)` reads the line, from its bytes where it can.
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

        // With a colour matrix: linear values from 0 to ONE, as scale gives them, on full lines. `even` and `odd` are the
        // factors of the even and odd columns.
        template<typename Sample>
        void to_linear(Sample sample, std::size_t width, uint16_t black, uint16_t white, float even, float odd,
                       uint16_t* __restrict__ line)
        {
            for (std::size_t i = 0; i < width; i += 2)
            {
                float const a = static_cast<float>(std::clamp(sample(i), black, white) - black);
                float const b = static_cast<float>(std::clamp(sample(i + 1), black, white) - black);
                line[i] = static_cast<uint16_t>(std::min(static_cast<int>(a * even + 0.5f), ONE));
                line[i + 1] = static_cast<uint16_t>(std::min(static_cast<int>(b * odd + 0.5f), ONE));
            }
            line[-1] = line[1];
            line[width] = line[width - 2];
        }

        // Each index's two neighbours on its line, plus one: the rounding of their mean.
        void neighbours(uint16_t const* __restrict__ line, std::size_t width, uint16_t* __restrict__ sums)
        {
            for (std::size_t i = 0; i < width; ++i)
            {
                sums[i] = static_cast<uint16_t>(line[i - 1] + line[i + 1] + 1);
            }
        }

        // Bilinear, on full lines of indices: the own colour (the row's red or blue), green and the other colour of every
        // pixel. `sums` hold each index's two neighbours on its line plus one, which rounds their mean. `sites` is all ones
        // at the own colour's columns, else zero. 16-bit intermediates and a mask loaded rather than computed keep the
        // vectorised loop in 16-bit lanes.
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

        // AArch64 (Apple M) runs out of load ports first, and extracts a 16-bit field in one instruction: there pack reads
        // its indices four at a time. x86 does the opposite.
#if defined(__aarch64__)
        constexpr bool WIDE_LOADS = true;
#else
        constexpr bool WIDE_LOADS = false;
#endif

        // Each pixel's three values through their tables, in output order, mirrored with `reverse`. Eight pixels go out
        // as three 8-byte words.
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
    }

    Plan::Plan(Settings const& settings, Depth depth)
        : settings_{settings}
        , depth_{depth}
    {
        assert(settings.black >= 0.0f and settings.black < settings.white and settings.white <= 1.0f);
        assert(std::ranges::all_of(settings.gains, [](float gain) { return gain >= 0.0f and gain <= MAX_GAIN; }));
        assert(std::ranges::all_of(settings.matrix, [](float m) { return m > -MAX_COEFFICIENT and m < MAX_COEFFICIENT; }));
        assert(settings.pixel_format == pfnc::RGB8 or settings.pixel_format == pfnc::BGR8);
        static_assert(std::tuple_size_v<decltype(curve_)> == ONE + 1);

        double const full = full_scale(depth);
        black_ = static_cast<int>(std::lround(settings.black * full));
        white_ = static_cast<int>(std::lround(settings.white * full));
        int const range = std::max(white_ - black_, 1);
        int const bits = std::bit_width(static_cast<unsigned>(std::max(white_, 1)));
        int const left = std::max(12 - bits, 0);
        int const right = std::max(bits - 12, 0);
        up_ = static_cast<uint16_t>(1 << left);
        down_ = 0;
        if (right > 0)
        {
            down_ = static_cast<uint16_t>(1 << (16 - right));
        }
        tabulate(settings.curve, curve_.data());
        for (std::size_t i = 0; i < matrix_.size(); ++i)
        {
            matrix_[i] = static_cast<int16_t>(std::lround(settings.matrix[i] * 4096.0f));
        }

        for (std::size_t channel = 0; channel < codes_.size(); ++channel)
        {
            factors_[channel] = settings.gains[channel] * ONE / static_cast<float>(range);
            float const factor = factors_[channel];
            for (std::size_t i = 0; i < codes_[channel].size(); ++i)
            {
                // The sample of the index, as one sample in a constant area would give it.
                float sample = std::ldexp(static_cast<float>(i), -left);
                if (right > 0)
                {
                    sample = static_cast<float>(std::min((static_cast<int>(i) << right) + (1 << (right - 1)), white_));
                }
                float const above_black = std::max(sample - static_cast<float>(black_), 0.0f);
                int const value = std::min(static_cast<int>(above_black * factor + 0.5f), ONE);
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
        , rows_(5 * 2 * (max_width / 2 + 2))
        , lines_(3 * (max_width + 2) + 3 * max_width)
        , linear_(6 * (max_width / 2))
        , planes_(6 * (max_width / 2))
        , sites_(max_width + 1)
    {
        for (std::size_t x = 0; x < sites_.size(); x += 2)
        {
            sites_[x] = 0xFFFF;
        }
    }

    result<void> Demosaic::convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out)
    {
        auto format = image_format(frame);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        Plan const plan{settings, format->depth};
        return convert(frame, plan, out, 0, frame.height);
    }

    result<void> Demosaic::convert(Frame const& frame, Plan const& plan, std::span<uint8_t> out, uint32_t first,
                                   uint32_t last)
    {
        assert(first <= last and last <= frame.height);
        Settings const& settings = plan.settings_;

        auto format = image_format(frame);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        if (format->layout != Layout::bayer)
        {
            return make_unexpected(Errc::not_implemented);
        }
        std::size_t const width = frame.width;
        int const height = static_cast<int>(frame.height);
        if (width % 2 != 0 or width < 4 or width > max_width_ or frame.height < 3 or out.size() / 3 / width < frame.height)
        {
            return make_unexpected(Errc::out_of_range);
        }
        assert(format->depth == plan.depth_);
        if (first == last)
        {
            return {};
        }

        bool const mixing = settings.matrix != IDENTITY;
        if (settings.quality == Quality::fast)
        {
            convert_fast(frame, *format, plan, out, first, last);
            return {};
        }

        std::size_t const pairs = width / 2;
        std::size_t const stride = line_bytes(*format, frame.width) + frame.padding_x;
        int const black = plan.black_;
        int const white = plan.white_;
        std::array<float, 3> const& factors = plan.factors_;
        bool const direct = not mixing and settings.curve == Curve::linear;
        uint8_t const* curve = plan.curve_.data();
        void (*interpolate_codes)(Window const&, int, std::size_t, uint8_t*) = interpolate<true, uint8_t>;
        void (*interpolate_linear)(Window const&, int, std::size_t, uint16_t*) = interpolate<true, uint16_t>;
        if (settings.quality == Quality::fast)
        {
            interpolate_codes = interpolate<false, uint8_t>;
            interpolate_linear = interpolate<false, uint16_t>;
        }

        std::size_t const half_stride = max_width_ / 2 + 2;
        auto half = [&](int y, int column) -> int16_t*
        {
            std::size_t const slot = static_cast<std::size_t>((y % 5 + 5) % 5);
            return rows_.data() + (2 * slot + static_cast<std::size_t>(column)) * half_stride + 1;
        };
        auto load = [&](int y)
        {
            int const row = reflect(y, height);
            unpack(format->depth, frame.buffer.data() + static_cast<std::size_t>(row) * stride, width, samples_.data());
            // A sample's channel, red 0, green 1, blue 2, is its column's and its row's distance from red.
            int const red_row = (row & 1) ^ format->red_y;
            scale(samples_.data(), pairs, black, white, factors[format->red_x + red_row], factors[(1 ^ format->red_x) + red_row],
                  half(y, 0), half(y, 1));
        };

        int step = 1;
        int row = static_cast<int>(first);
        if (settings.reverse_y)
        {
            step = -1;
            row = height - 1 - row;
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
            int const blue_row = (row & 1) ^ format->red_y;
            int const colour = format->red_x ^ blue_row;
            // The planes in output order: the three channels of the even column's pixel, then of the odd column's. The
            // own colour is red on a red row, blue on a blue row.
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

            uint8_t* const line = out.data() + y * width * 3;
            if (direct)
            {
                interpolate_codes(window, colour, pairs, planes_.data());
                interleave(planes_of(planes_.data()), pairs, settings.reverse_x, line);
                continue;
            }
            interpolate_linear(window, colour, pairs, linear_.data());
            if (mixing)
            {
                // Each site group holds its own colour, green, then the other colour.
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
        }
        return {};
    }

    void Demosaic::convert_fast(Frame const& frame, Format format, Plan const& plan, std::span<uint8_t> out, uint32_t first,
                                uint32_t last)
    {
        Settings const& settings = plan.settings_;
        std::size_t const width = frame.width;
        int const height = static_cast<int>(frame.height);
        std::size_t const stride = line_bytes(format, frame.width) + frame.padding_x;
        uint16_t const black = static_cast<uint16_t>(plan.black_);
        uint16_t const white = static_cast<uint16_t>(plan.white_);
        bool const mixing = settings.matrix != IDENTITY;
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
            // A sample's channel, red 0, green 1, blue 2, is its column's and its row's distance from red.
            int const red_row = (row & 1) ^ format.red_y;
            float const even = plan.factors_[static_cast<std::size_t>(format.red_x + red_row)];
            float const odd = plan.factors_[static_cast<std::size_t>((1 ^ format.red_x) + red_row)];
            auto convert = [&](auto sample)
            {
                if (mixing)
                {
                    to_linear(sample, width, black, white, even, odd, line);
                    return;
                }
                if (white < full)
                {
                    to_indices<true>(sample, width, white, plan.up_, plan.down_, line);
                    return;
                }
                to_indices<false>(sample, width, white, plan.up_, plan.down_, line);
            };
            if (format.depth == Depth::bits8 or format.depth == Depth::packed12)
            {
                unpack(format.depth, bytes, width, samples_.data());
                uint16_t const* const samples = samples_.data();
                convert([samples](std::size_t i) { return samples[i]; });
            }
            else
            {
                static_assert(std::endian::native == std::endian::little);
                convert([bytes, full](std::size_t i)
                {
                    uint16_t sample;
                    std::memcpy(&sample, bytes + 2 * i, sizeof(sample));
                    return static_cast<uint16_t>(sample & full);
                });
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
        for (int k = -1; k <= 1; ++k)
        {
            load(row + k);
        }
        uint16_t* const own = linear_.data();
        uint16_t* const green = own + width;
        uint16_t* const other = green + width;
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
            uint8_t* const line = out.data() + y * width * 3;
            if (settings.reverse_x)
            {
                pack<true>(planes, tables, width, line);
                continue;
            }
            pack<false>(planes, tables, width, line);
        }
    }
}
