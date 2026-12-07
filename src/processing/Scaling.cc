#include "processing/Scaling.h"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>

#include "kickcam/PixelFormat.h"

namespace kickcam::processing
{
    Scaling scaling_of(Settings const& settings, Depth depth)
    {
        assert(settings.black >= 0.0f and settings.black < settings.white and settings.white <= 1.0f);
        assert(std::ranges::all_of(settings.gains, [](float gain) { return gain >= 0.0f and gain <= MAX_GAIN; }));
        assert(std::ranges::all_of(settings.matrix, [](float m) { return m > -MAX_COEFFICIENT and m < MAX_COEFFICIENT; }));
        assert(settings.pixel_format == pfnc::RGB8 or settings.pixel_format == pfnc::BGR8);

        Scaling scaling{};
        double const full = full_scale(depth);
        scaling.black = static_cast<int>(std::lround(settings.black * full));
        scaling.white = static_cast<int>(std::lround(settings.white * full));
        int const bits = std::bit_width(static_cast<unsigned>(std::max(scaling.white, 1)));
        scaling.up = 1u << std::max(12 - bits, 0);
        scaling.right = std::max(bits - 12, 0);
        if (scaling.right > 0)
        {
            scaling.down = 1u << (16 - scaling.right);
        }
        float const range = static_cast<float>(std::max(scaling.white - scaling.black, 1));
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

    std::array<uint8_t, ONE + 1> tabulate(Curve curve)
    {
        std::array<uint8_t, ONE + 1> codes;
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
            codes[static_cast<std::size_t>(i)] = static_cast<uint8_t>(std::lround(encoded * 255.0));
        }
        return codes;
    }
}
