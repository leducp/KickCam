#include "processing/Scaling.h"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <limits>

#include "kickcam/PixelFormat.h"

namespace kickcam::processing
{
    namespace
    {
        // IEC 61966-2-1, from linear values to encoded ones, both from 0 to 1.
        double srgb(double linear)
        {
            if (linear <= 0.0031308)
            {
                return 12.92 * linear;
            }
            return 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
        }

        double srgb_inverse(double encoded)
        {
            if (encoded <= 0.04045)
            {
                return encoded / 12.92;
            }
            return std::pow((encoded + 0.055) / 1.055, 2.4);
        }

        Matrix matrix_of(Encoding encoding)
        {
            double red = 0.299;
            double blue = 0.114;
            double luma = 219.0 / 255.0;
            double chroma = 224.0 / 255.0;
            switch (encoding)
            {
                case Encoding::rgb:   { return {1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0}; }
                case Encoding::jfif:  { luma = 1.0; chroma = 1.0; break; }
                case Encoding::bt601: { break; }
                case Encoding::bt709: { red = 0.2126; blue = 0.0722; break; }
            }
            double const green = 1.0 - red - blue;
            double const cb = chroma / (2.0 * (1.0 - blue));
            double const cr = chroma / (2.0 * (1.0 - red));
            return {luma * red, luma * green, luma * blue,
                    -cb * red, -cb * green, cb * (1.0 - blue),
                    cr * (1.0 - red), -cr * green, -cr * blue};
        }

        std::array<int32_t, 3> offsets_of(Encoding encoding)
        {
            switch (encoding)
            {
                case Encoding::rgb:  { return {0, 0, 0}; }
                case Encoding::jfif: { return {0, 128, 128}; }
                default:             { return {16, 128, 128}; }
            }
        }

        result<Admission> admit(Format format, uint32_t width, uint32_t height, Settings const& settings)
        {
            auto target = target_of(settings.pixel_format);
            if (not target)
            {
                return std::unexpected(target.error());
            }
            if (auto checked = check_scale(settings.scale, format.layout); not checked)
            {
                return std::unexpected(checked.error());
            }
            Detail const& detail = settings.detail;
            if (detail.false_colour == FalseColour::median and (detail.median_passes == 0 or detail.median_passes > MAX_MEDIAN_PASSES))
            {
                return make_unexpected(Errc::out_of_range);
            }
            if (not (settings.gamma >= GAMMA_MIN and settings.gamma <= GAMMA_MAX))
            {
                return make_unexpected(Errc::out_of_range);
            }
            for (float offset : settings.black_offsets)
            {
                if (not (offset >= 0.0f and settings.black + offset < settings.white))
                {
                    return make_unexpected(Errc::out_of_range);
                }
            }
            uint32_t const scaled_width = scaled(width, settings.scale);
            uint32_t const scaled_height = scaled(height, settings.scale);
            return image_bytes(settings.pixel_format, scaled_width, scaled_height).transform([&](std::size_t bytes)
            {
                return Admission{format, *target, scaled_width, scaled_height, bytes};
            });
        }
    }

    Matrix inverse(Matrix const& m)
    {
        Matrix cofactors{m[4] * m[8] - m[5] * m[7], m[2] * m[7] - m[1] * m[8], m[1] * m[5] - m[2] * m[4],
                         m[5] * m[6] - m[3] * m[8], m[0] * m[8] - m[2] * m[6], m[2] * m[3] - m[0] * m[5],
                         m[3] * m[7] - m[4] * m[6], m[1] * m[6] - m[0] * m[7], m[0] * m[4] - m[1] * m[3]};
        double const determinant = m[0] * cofactors[0] + m[1] * cofactors[3] + m[2] * cofactors[6];
        for (double& c : cofactors)
        {
            c /= determinant;
        }
        return cofactors;
    }

    Transform transform(Encoding from, Encoding to)
    {
        Matrix const a = matrix_of(to);
        Matrix const b = inverse(matrix_of(from));
        std::array<int32_t, 3> const in = offsets_of(from);
        std::array<int32_t, 3> const out = offsets_of(to);
        Transform t{};
        for (std::size_t i = 0; i < 3; ++i)
        {
            t.offset[i] = (out[i] << 16) + (1 << 15);
            for (std::size_t j = 0; j < 3; ++j)
            {
                double sum = 0.0;
                for (std::size_t k = 0; k < 3; ++k)
                {
                    sum += a[3 * i + k] * b[3 * k + j];
                }
                t.matrix[3 * i + j] = static_cast<int32_t>(std::lround(sum * 65536.0));
                t.offset[i] -= t.matrix[3 * i + j] * in[j];
            }
        }
        return t;
    }

    result<Target> target_of(uint32_t pixel_format)
    {
        switch (pixel_format)
        {
            case pfnc::RGB8:                              { return Target{Output::rgb, Encoding::rgb}; }
            case pfnc::BGR8:                              { return Target{Output::bgr, Encoding::rgb}; }
            case pfnc::YCbCr422_8:                        { return Target{Output::ycbcr422, Encoding::jfif}; }
            case pfnc::YCbCr601_422_8:                    { return Target{Output::ycbcr422, Encoding::bt601}; }
            case pfnc::YCbCr709_422_8:                    { return Target{Output::ycbcr422, Encoding::bt709}; }
            case pfnc::YCbCr420_8_YY_CbCr_Semiplanar:     { return Target{Output::ycbcr420, Encoding::jfif}; }
            case pfnc::YCbCr601_420_8_YY_CbCr_Semiplanar: { return Target{Output::ycbcr420, Encoding::bt601}; }
            case pfnc::YCbCr709_420_8_YY_CbCr_Semiplanar: { return Target{Output::ycbcr420, Encoding::bt709}; }
            default:                                      { return make_unexpected(Errc::not_implemented); }
        }
    }

    result<std::size_t> image_bytes(uint32_t pixel_format, uint32_t width, uint32_t height)
    {
        auto target = target_of(pixel_format);
        if (not target)
        {
            return std::unexpected(target.error());
        }
        std::size_t const pixels = std::size_t{width} * height;
        if (pixels > std::numeric_limits<std::size_t>::max() / 3)
        {
            return make_unexpected(Errc::out_of_range);
        }
        switch (target->output)
        {
            case Output::rgb:
            case Output::bgr:
            {
                return pixels * 3;
            }
            case Output::ycbcr422:
            {
                if (width % 2 != 0)
                {
                    return make_unexpected(Errc::out_of_range);
                }
                return pixels * 2;
            }
            case Output::ycbcr420:
            {
                if (width % 2 != 0 or height % 2 != 0)
                {
                    return make_unexpected(Errc::out_of_range);
                }
                return pixels * 3 / 2;
            }
        }
        return pixels * 3;
    }

    Detail detail_of(Quality quality)
    {
        switch (quality)
        {
            case Quality::fast:     { return {.interpolation = Interpolation::bilinear, .fast_idct = true}; }
            case Quality::balanced: { break; }
            case Quality::high:     { return {.interpolation = Interpolation::gbtf}; }
        }
        return {};
    }

    uint32_t scaled(uint32_t length, Scale scale)
    {
        uint32_t const divisor = static_cast<uint32_t>(scale);
        assert(std::has_single_bit(divisor) and divisor <= 8);
        uint32_t out = length / divisor;
        if (length % divisor != 0)
        {
            ++out;
        }
        return out;
    }

    result<void> check_scale(Scale scale, Layout layout)
    {
        if (scale == Scale::one)
        {
            return {};
        }
        if (layout != Layout::jpeg or (scale != Scale::half and scale != Scale::quarter and scale != Scale::eighth))
        {
            return make_unexpected(Errc::not_implemented);
        }
        return {};
    }

    Scaling scaling_of(Settings const& settings, Depth depth)
    {
        assert(settings.black >= 0.0f and settings.black < settings.white and settings.white <= 1.0f);
        assert(std::ranges::all_of(settings.gains, [](float gain) { return gain >= 0.0f and gain <= MAX_GAIN; }));
        assert(std::ranges::all_of(settings.matrix, [](float m) { return m > -MAX_COEFFICIENT and m < MAX_COEFFICIENT; }));

        Scaling scaling{};
        double const full = full_scale(depth);
        for (std::size_t c = 0; c < scaling.black.size(); ++c)
        {
            scaling.black[c] = static_cast<int>(std::lround((settings.black + settings.black_offsets[c]) * full));
        }
        int const common = static_cast<int>(std::lround(settings.black * full));
        scaling.white = static_cast<int>(std::lround(settings.white * full));
        int const bits = std::bit_width(static_cast<unsigned>(std::max(scaling.white, 1)));
        scaling.up = 1u << std::max(12 - bits, 0);
        scaling.right = std::max(bits - 12, 0);
        if (scaling.right > 0)
        {
            scaling.down = 1u << (16 - scaling.right);
        }
        float const range = static_cast<float>(std::max(scaling.white - common, 1));
        for (std::size_t i = 0; i < scaling.factors.size(); ++i)
        {
            scaling.factors[i] = settings.gains[i] * ONE / range;
        }
        for (std::size_t i = 0; i < scaling.matrix.size(); ++i)
        {
            scaling.matrix[i] = static_cast<int16_t>(std::min(std::lround(settings.matrix[i] * 4096.0f), long{INT16_MAX}));
        }
        return scaling;
    }

    std::size_t gamma_index(float gamma)
    {
        long const index = std::lround((static_cast<double>(gamma) - GAMMA_MIN) / GAMMA_STEP);
        return static_cast<std::size_t>(std::clamp(index, 0L, static_cast<long>(GAMMAS) - 1));
    }

    bool plain(Settings const& settings)
    {
        return settings.curve == Curve::linear and gamma_index(settings.gamma) == 10;
    }

    std::array<uint8_t, ONE + 1> tabulate(Curve curve, std::size_t gamma)
    {
        // Twentieths keep a gamma of 1 exact.
        double const exponent = 20.0 / static_cast<double>(10 + gamma);
        std::array<uint8_t, ONE + 1> codes;
        for (int i = 0; i <= ONE; ++i)
        {
            double const linear = std::pow(static_cast<double>(i) / ONE, exponent);
            double encoded = linear;
            if (curve == Curve::srgb)
            {
                encoded = srgb(linear);
            }
            codes[static_cast<std::size_t>(i)] = static_cast<uint8_t>(std::lround(encoded * 255.0));
        }
        return codes;
    }

    SrgbTables const& srgb_tables()
    {
        static SrgbTables const tables = []
        {
            SrgbTables t;
            for (int i = 0; i <= ONE; ++i)
            {
                double const value = static_cast<double>(i) / ONE;
                t.encode[static_cast<std::size_t>(i)] = static_cast<uint16_t>(std::lround(ONE * srgb(value)));
                t.decode[static_cast<std::size_t>(i)] = static_cast<uint16_t>(std::lround(ONE * srgb_inverse(value)));
            }
            return t;
        }();
        return tables;
    }

    bool encoded(Interpolation interpolation)
    {
        return interpolation == Interpolation::gbtf or interpolation == Interpolation::mlri;
    }

    result<Admission> admit(Frame const& frame, Settings const& settings)
    {
        auto format = image_format(frame);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        return admit(*format, frame.width, frame.height, settings);
    }

    result<Admission> admit(uint32_t pixel_format, uint32_t width, uint32_t height, Settings const& settings)
    {
        auto format = image_format(pixel_format, width, height);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        return admit(*format, width, height, settings);
    }
}
