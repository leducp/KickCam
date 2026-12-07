#include "Pixels.h"

#include "kickcam/processing/Format.h"

#include <algorithm>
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

    result<double> mean_level(Frame const& frame)
    {
        auto format = processing::image_format(frame);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        if (format->layout == Layout::depth or format->layout == Layout::jpeg)
        {
            return make_unexpected(Errc::not_implemented);
        }
        std::size_t const stride = processing::line_bytes(*format, frame.width) + frame.padding_x;
        std::size_t line = frame.width;
        if (format->layout == Layout::rgb or format->layout == Layout::bgr)
        {
            line *= 3;
        }
        // YUV: the luma of each pixel, every other sample.
        std::size_t step = 1;
        std::size_t luma = 0;
        if (format->layout == Layout::yuyv or format->layout == Layout::uyvy)
        {
            step = 2;
            if (format->layout == Layout::uyvy)
            {
                luma = 1;
            }
        }
        std::vector<uint16_t> samples(line * step);
        uint64_t sum = 0;
        uint64_t count = 0;
        // An odd step reaches every position of a Bayer cell and every channel of an RGB pixel.
        for (std::size_t y = 0; y < frame.height; y += 7)
        {
            processing::unpack(format->depth, frame.buffer.data() + y * stride, samples.size(), samples.data());
            for (std::size_t x = 0; x < line; x += 7)
            {
                sum += samples[x * step + luma];
                ++count;
            }
        }
        return static_cast<double>(sum) / static_cast<double>(count) / processing::full_scale(format->depth);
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
