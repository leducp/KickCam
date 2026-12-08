#include "Pixels.h"

#include "kickcam/processing/Format.h"
#include "kickcam/processing/Statistics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <vector>

namespace kickcam::viewer
{
    using processing::Layout;

    bool gamma_encoded(Layout layout)
    {
        return layout == Layout::yuyv or layout == Layout::uyvy or layout == Layout::jpeg;
    }

    result<double> mean_level(Frame const& frame, double highlights)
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
            if (auto centre = crop(frame, {x, y, (right - x + 7) / 8 * 8, bottom - y}))
            {
                measured = measure(*centre);
            }
        }
        return measured.and_then([&] { return processing::mean_level(statistics, highlights); });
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

    result<Frame> crop(Frame const& frame, Region region)
    {
        auto format = processing::image_format(frame);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        if (format->layout == Layout::jpeg)
        {
            return make_unexpected(Errc::not_implemented);
        }
        uint32_t const group = processing::alignment(format->depth);
        uint32_t const origin = std::lcm(group, 2u);
        uint32_t const x = region.x / origin * origin;
        uint32_t const y = region.y & ~uint32_t{1};
        uint32_t const right = static_cast<uint32_t>(std::min<uint64_t>(uint64_t{region.x} + region.width, frame.width));
        uint32_t const bottom = static_cast<uint32_t>(std::min<uint64_t>(uint64_t{region.y} + region.height, frame.height));
        if (x >= right or y >= bottom or right - x < group)
        {
            return make_unexpected(Errc::out_of_range);
        }
        std::size_t const stride = processing::line_bytes(*format, frame.width) + frame.padding_x;
        std::size_t const offset = y * stride + processing::line_bytes(*format, x);
        Frame cropped = frame;
        cropped.buffer = frame.buffer.subspan(offset);
        cropped.size = frame.size - offset;
        cropped.width = (right - x) / group * group;
        cropped.height = bottom - y;
        cropped.padding_x = static_cast<uint16_t>(stride - processing::line_bytes(*format, cropped.width));
        if (cropped.padding_x != stride - processing::line_bytes(*format, cropped.width))
        {
            return make_unexpected(Errc::out_of_range);
        }
        return cropped;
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
