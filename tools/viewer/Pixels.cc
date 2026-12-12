#include "Pixels.h"

#include "kickcam/processing/Format.h"
#include "kickcam/processing/Statistics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace kickcam::viewer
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
}
