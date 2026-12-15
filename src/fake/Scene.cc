#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <numbers>
#include <utility>

#include "kickcam/fake/Scene.h"

namespace kickcam::fake
{
    namespace
    {
        constexpr float BACKGROUND = 0.18f;
        constexpr float CARD = 0.03f;
        constexpr float DARK = 0.02f;
        constexpr float LIGHT = 0.9f;
        constexpr int SPOKES = 36;
        constexpr float BAR = 0.75f;

        struct Chart
        {
            double x0;
            double y0;
            double pitch;
        };

        Chart chart_of(uint32_t width, uint32_t height)
        {
            double const pitch = std::min(width * 0.9 / 6.0, height * 0.9 / 4.0);
            return {(width - 6.0 * pitch) / 2.0, (height - 4.0 * pitch) / 2.0, pitch};
        }

        // The pixels whose centre lies in [from, to).
        std::pair<uint32_t, uint32_t> pixels(double from, double to, uint32_t size)
        {
            auto const edge = [size](double at)
            {
                return static_cast<uint32_t>(std::clamp(std::ceil(at - 0.5), 0.0, static_cast<double>(size)));
            };
            return {edge(from), edge(to)};
        }

        void fill(std::span<float> scene, uint32_t width, uint32_t height, double left, double top, double right, double bottom,
                  std::array<float, 3> const& rgb)
        {
            auto const [x0, x1] = pixels(left, right, width);
            auto const [y0, y1] = pixels(top, bottom, height);
            for (uint32_t y = y0; y < y1; ++y)
            {
                for (uint32_t x = x0; x < x1; ++x)
                {
                    std::ranges::copy(rgb, scene.begin() + (std::size_t{y} * width + x) * 3);
                }
            }
        }

        void color_checker(std::span<float> scene, uint32_t width, uint32_t height)
        {
            std::ranges::fill(scene, BACKGROUND);
            Chart const chart = chart_of(width, height);
            double const p = chart.pitch;
            fill(scene, width, height, chart.x0 - p / 4, chart.y0 - p / 4, chart.x0 + 6.25 * p, chart.y0 + 4.25 * p, {CARD, CARD, CARD});
            for (std::size_t patch = 0; patch < processing::PATCHES; ++patch)
            {
                double const left = chart.x0 + static_cast<double>(patch % 6) * p;
                double const top = chart.y0 + static_cast<double>(patch / 6) * p;
                std::array<float, 3> rgb{};
                for (std::size_t c = 0; c < 3; ++c)
                {
                    rgb[c] = srgb_to_linear(processing::CHECKER_SRGB[patch][c] / 255.0f);
                }
                fill(scene, width, height, left + 0.1 * p, top + 0.1 * p, left + 0.9 * p, top + 0.9 * p, rgb);
            }
        }

        template<typename Value>
        void each_pixel(std::span<float> scene, uint32_t width, uint32_t height, Value&& value)
        {
            for (uint32_t y = 0; y < height; ++y)
            {
                for (uint32_t x = 0; x < width; ++x)
                {
                    float const v = value(x + 0.5 - width / 2.0, y + 0.5 - height / 2.0, x);
                    std::fill_n(scene.begin() + (std::size_t{y} * width + x) * 3, 3, v);
                }
            }
        }

        void siemens_star(std::span<float> scene, uint32_t width, uint32_t height)
        {
            double const radius = 0.45 * std::min(width, height);
            double const sector = std::numbers::pi / SPOKES;
            each_pixel(scene, width, height, [&](double dx, double dy, uint32_t)
            {
                double const r = std::hypot(dx, dy);
                if (r >= radius)
                {
                    return BACKGROUND;
                }
                double const t = (std::atan2(dy, dx) + std::numbers::pi) / sector;
                double const fraction = t - std::floor(t);
                float own = DARK;
                float other = LIGHT;
                if (static_cast<int64_t>(std::floor(t)) % 2 == 0)
                {
                    std::swap(own, other);
                }
                // Coverage from the distance to the nearest spoke edge, in pixels.
                double const distance = r * std::min(fraction, 1.0 - fraction) * sector;
                float const share = static_cast<float>(std::min(1.0, 0.5 + distance));
                return share * own + (1.0f - share) * other;
            });
        }

        void zone_plate(std::span<float> scene, uint32_t width, uint32_t height)
        {
            double const k = std::numbers::pi / std::min(width, height);
            each_pixel(scene, width, height, [k](double dx, double dy, uint32_t)
            {
                return static_cast<float>(0.5 + 0.45 * std::cos(k * (dx * dx + dy * dy)));
            });
        }

        void color_bars(std::span<float> scene, uint32_t width, uint32_t height)
        {
            constexpr std::array<std::array<float, 3>, 8> BARS{{
                {1, 1, 1}, {1, 1, 0}, {0, 1, 1}, {0, 1, 0}, {1, 0, 1}, {1, 0, 0}, {0, 0, 1}, {0, 0, 0},
            }};
            for (uint32_t y = 0; y < height; ++y)
            {
                for (uint32_t x = 0; x < width; ++x)
                {
                    std::array<float, 3> const& bar = BARS[std::size_t{x} * BARS.size() / width];
                    for (std::size_t c = 0; c < 3; ++c)
                    {
                        scene[(std::size_t{y} * width + x) * 3 + c] = BAR * bar[c];
                    }
                }
            }
        }

        void gradient(std::span<float> scene, uint32_t width, uint32_t height)
        {
            each_pixel(scene, width, height, [width](double, double, uint32_t x)
            {
                return static_cast<float>((x + 0.5) / width);
            });
        }
    }

    void render(Pattern pattern, uint32_t width, uint32_t height, std::span<float> scene)
    {
        assert(scene.size() == std::size_t{width} * height * 3);
        switch (pattern)
        {
            case Pattern::color_checker: { color_checker(scene, width, height); return; }
            case Pattern::siemens_star:  { siemens_star(scene, width, height);  return; }
            case Pattern::zone_plate:    { zone_plate(scene, width, height);    return; }
            case Pattern::color_bars:    { color_bars(scene, width, height);    return; }
            case Pattern::gradient:      { gradient(scene, width, height);      return; }
        }
    }

    processing::Corners checker_corners(uint32_t width, uint32_t height)
    {
        Chart const chart = chart_of(width, height);
        auto const centre = [&chart](int column, int row)
        {
            return processing::Point{chart.x0 + (column + 0.5) * chart.pitch - 0.5, chart.y0 + (row + 0.5) * chart.pitch - 0.5};
        };
        return {centre(0, 0), centre(5, 0), centre(5, 3), centre(0, 3)};
    }

    float srgb_to_linear(float encoded)
    {
        if (encoded <= 0.04045f)
        {
            return encoded / 12.92f;
        }
        return std::pow((encoded + 0.055f) / 1.055f, 2.4f);
    }

    float linear_to_srgb(float linear)
    {
        if (linear <= 0.0031308f)
        {
            return linear * 12.92f;
        }
        return 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
    }
}
