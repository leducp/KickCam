#include "Pixels.h"

#include "kickcam/processing/Format.h"
#include "kickcam/processing/Statistics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <vector>

namespace kickcam::ui
{
    using processing::Layout;

    bool gamma_encoded(Layout layout)
    {
        return layout == Layout::yuyv or layout == Layout::uyvy or layout == Layout::jpeg;
    }

    namespace
    {
        result<processing::Statistics> statistics_of(Frame const& frame)
        {
            processing::Statistics statistics;
            auto measure = [&](Frame const& part)
            {
                return processing::accumulate(part, 0.0f, 1.0f, 0, part.height, statistics);
            };
            auto measured = measure(frame);
            if (measured and processing::image_format(frame)->layout != Layout::bayer)
            {
                // accumulate samples every eighth pixel from the origin: the centre third starts and ends on that grid.
                uint32_t const x = (frame.width + 23) / 24 * 8;
                uint32_t const y = (frame.height + 23) / 24 * 8;
                uint32_t const right = std::max((2 * frame.width + 2) / 3, x);
                uint32_t const bottom = std::max((2 * frame.height + 2) / 3, y);
                if (auto centre = processing::crop(frame, {x, y, (right - x + 7) / 8 * 8, bottom - y}))
                {
                    measured = measure(*centre);
                }
            }
            return measured.transform([&] { return statistics; });
        }
    }

    result<double> exposure_level(Frame const& frame, double highlights, double target)
    {
        return statistics_of(frame).and_then([&](processing::Statistics const& statistics) -> result<double>
        {
            auto mean = processing::mean_level(statistics, highlights);
            auto top = processing::level_at(statistics, 0.995);
            if (not mean or not top)
            {
                return make_unexpected(Errc::out_of_range);
            }
            return std::max(*mean, target * *top / 0.95);
        });
    }

    result<double> mean_level(Frame const& frame, double highlights)
    {
        return statistics_of(frame).and_then([&](processing::Statistics const& statistics)
        {
            return processing::mean_level(statistics, highlights);
        });
    }

    void widen(Frame const& frame, processing::Format format, std::vector<uint16_t>& samples)
    {
        std::size_t const stride = processing::line_bytes(format, frame.width) + frame.padding_x;
        samples.resize(std::size_t{frame.width} * frame.height);
        for (std::size_t y = 0; y < frame.height; ++y)
        {
            processing::unpack(format.depth, frame.buffer.data() + y * stride, frame.width, samples.data() + y * frame.width);
        }
    }

    std::array<uint8_t, 3> depth_colour(double t)
    {
        struct Stop
        {
            double t;
            double red;
            double green;
            double blue;
        };
        constexpr std::array<Stop, 6> STOPS{{
            {0.0, 0.0, 0.0, 128.0}, {0.125, 0.0, 0.0, 255.0}, {0.375, 0.0, 255.0, 255.0},
            {0.625, 255.0, 255.0, 0.0}, {0.875, 255.0, 0.0, 0.0}, {1.0, 128.0, 0.0, 0.0},
        }};
        t = std::clamp(t, 0.0, 1.0);
        std::size_t i = 1;
        while (i + 1 < STOPS.size() and STOPS[i].t < t)
        {
            ++i;
        }
        Stop const& low = STOPS[i - 1];
        Stop const& high = STOPS[i];
        double const f = (t - low.t) / (high.t - low.t);
        auto mixed = [f](double a, double b) { return static_cast<uint8_t>(std::lround(a + (b - a) * f)); };
        return {mixed(low.red, high.red), mixed(low.green, high.green), mixed(low.blue, high.blue)};
    }

    std::string describe_pixel(Frame const& frame, uint32_t x, uint32_t y, std::vector<uint16_t>& scratch)
    {
        auto format = processing::image_format(frame);
        if (not format or format->layout == Layout::jpeg or x >= frame.width or y >= frame.height)
        {
            return {};
        }
        std::size_t per_pixel = 1;
        std::size_t count = std::size_t{x} + 1;
        if (format->layout == Layout::rgb or format->layout == Layout::bgr)
        {
            per_pixel = 3;
            count = per_pixel * (std::size_t{x} + 1);
        }
        else if (format->layout == Layout::yuyv or format->layout == Layout::uyvy)
        {
            per_pixel = 2;
            count = 4 * (std::size_t{x} / 2 + 1);
            // The last pixel of an odd width has no complete pair to read its chroma from.
            if (count > 2 * std::size_t{frame.width})
            {
                return {};
            }
        }
        std::size_t const stride = processing::line_bytes(*format, frame.width) + frame.padding_x;
        scratch.resize(count);
        processing::unpack(format->depth, frame.buffer.data() + std::size_t{y} * stride, count, scratch.data());
        uint16_t const* pixel = scratch.data() + per_pixel * x;
        switch (format->layout)
        {
            case Layout::mono:
            {
                return std::format("raw {}", pixel[0]);
            }
            case Layout::depth:
            {
                return std::format("depth {}", pixel[0]);
            }
            case Layout::bayer:
            {
                bool const red_column = static_cast<int>(x % 2) == format->red_x;
                bool const red_row = static_cast<int>(y % 2) == format->red_y;
                char const* colour = "G";
                if (red_column and red_row)
                {
                    colour = "R";
                }
                else if (not red_column and not red_row)
                {
                    colour = "B";
                }
                return std::format("raw {} ({})", pixel[0], colour);
            }
            case Layout::rgb:
            {
                return std::format("R {}  G {}  B {}", pixel[0], pixel[1], pixel[2]);
            }
            case Layout::bgr:
            {
                return std::format("R {}  G {}  B {}", pixel[2], pixel[1], pixel[0]);
            }
            case Layout::yuyv:
            {
                uint16_t const* pair = scratch.data() + std::size_t{x} / 2 * 4;
                return std::format("Y {}  U {}  V {}", scratch[2 * std::size_t{x}], pair[1], pair[3]);
            }
            case Layout::uyvy:
            {
                uint16_t const* pair = scratch.data() + std::size_t{x} / 2 * 4;
                return std::format("Y {}  U {}  V {}", scratch[2 * std::size_t{x} + 1], pair[0], pair[2]);
            }
            case Layout::jpeg:
            {
                return {};
            }
        }
        return {};
    }
}
