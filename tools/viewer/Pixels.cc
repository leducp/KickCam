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
        auto format = processing::image_format(frame);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        processing::Statistics statistics;
        if (format->layout == Layout::bayer)
        {
            return processing::accumulate(frame, 0.0f, 1.0f, 0, frame.height, statistics).and_then([&]
            {
                return processing::mean_level(statistics, highlights);
            });
        }
        if (format->layout == Layout::depth or format->layout == Layout::jpeg)
        {
            return make_unexpected(Errc::not_implemented);
        }
        std::size_t channels = 1;
        if (format->layout == Layout::rgb or format->layout == Layout::bgr)
        {
            channels = 3;
        }
        else if (format->layout == Layout::yuyv or format->layout == Layout::uyvy)
        {
            channels = 2;
        }
        statistics.range = processing::full_scale(format->depth);
        std::size_t const stride = processing::line_bytes(*format, frame.width) + frame.padding_x;
        // A step of eight pixels starts every sample on a whole packing group and on the first pixel of a YUV pair.
        constexpr uint32_t STEP = 8;
        for (uint32_t y = 0; y < frame.height; y += STEP)
        {
            uint8_t const* line = frame.buffer.data() + y * stride;
            bool const middle_row = 3 * uint64_t{y} >= frame.height and 3 * uint64_t{y} < 2 * uint64_t{frame.height};
            for (uint32_t x = 0; x < frame.width; x += STEP)
            {
                std::array<uint16_t, 3> pixel{};
                processing::unpack(format->depth, line + processing::line_bytes(*format, x), channels, pixel.data());
                uint32_t luma = pixel[0];
                if (channels == 3)
                {
                    luma = (pixel[0] + 2u * pixel[1] + pixel[2] + 2u) / 4u;
                }
                else if (format->layout == Layout::uyvy)
                {
                    luma = pixel[1];
                }
                uint64_t weight = 1;
                if (middle_row and 3 * uint64_t{x} >= frame.width and 3 * uint64_t{x} < 2 * uint64_t{frame.width})
                {
                    weight = 2;
                }
                std::size_t const bin = std::size_t{luma} * processing::BINS / (statistics.range + 1);
                statistics.bin_cells[bin] += weight;
                statistics.bin_sums[bin] += luma * weight;
            }
        }
        return processing::mean_level(statistics, highlights);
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
