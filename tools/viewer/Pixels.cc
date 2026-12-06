#include "Pixels.h"

#include "kickcam/PixelFormat.h"

#include <algorithm>
#include <cmath>

namespace kickcam::viewer
{
    double full_scale(Depth depth)
    {
        switch (depth)
        {
            case Depth::bits8:    { return 255.0; }
            case Depth::bits10:   { return 1023.0; }
            case Depth::bits12:   { return 4095.0; }
            case Depth::bits16:   { return 65535.0; }
            case Depth::packed12: { return 4095.0; }
        }
        return 255.0;
    }

    namespace
    {
        // Sample 0 or 1 of a 12Packed pair: three bytes, the middle one holding the low bits of both.
        int packed12(uint8_t const* pair, std::size_t which)
        {
            if (which == 0)
            {
                return pair[0] << 4 | (pair[1] & 0xF);
            }
            return pair[2] << 4 | pair[1] >> 4;
        }

        int channels(Layout layout)
        {
            switch (layout)
            {
                case Layout::rgb:
                case Layout::bgr:  { return 3; }
                case Layout::yuyv:
                case Layout::uyvy: { return 2; }
                default:           { return 1; }
            }
        }

        class Samples
        {
        public:
            Samples(Frame const& frame, Format format)
                : data_{frame.buffer.data()}
                , stride_{line_bytes(format, frame.width) + frame.padding_x}
                , depth_{format.depth}
            {
            }

            // x counts samples along the line: three per pixel in RGB.
            int at(std::size_t x, std::size_t y) const
            {
                uint8_t const* line = data_ + y * stride_;
                switch (depth_)
                {
                    case Depth::bits8:
                    {
                        return line[x];
                    }
                    case Depth::bits10:
                    case Depth::bits12:
                    case Depth::bits16:
                    {
                        return (line[x * 2] | line[x * 2 + 1] << 8) & static_cast<int>(full_scale(depth_));
                    }
                    case Depth::packed12:
                    {
                        return packed12(line + x / 2 * 3, x % 2);
                    }
                }
                return 0;
            }

        private:
            uint8_t const* data_;
            std::size_t stride_;
            Depth depth_;
        };
    }

    result<Format> format_of(uint32_t pixel_format)
    {
        switch (pixel_format)
        {
            case pfnc::Mono8:           { return Format{Layout::mono, Depth::bits8, 0, 0}; }
            case pfnc::Mono10:          { return Format{Layout::mono, Depth::bits10, 0, 0}; }
            case pfnc::Mono12:          { return Format{Layout::mono, Depth::bits12, 0, 0}; }
            case pfnc::Mono16:          { return Format{Layout::mono, Depth::bits16, 0, 0}; }
            case pfnc::RGB8:            { return Format{Layout::rgb, Depth::bits8, 0, 0}; }
            case pfnc::BGR8:            { return Format{Layout::bgr, Depth::bits8, 0, 0}; }
            case pfnc::BayerRG8:        { return Format{Layout::bayer, Depth::bits8, 0, 0}; }
            case pfnc::BayerGR8:        { return Format{Layout::bayer, Depth::bits8, 1, 0}; }
            case pfnc::BayerGB8:        { return Format{Layout::bayer, Depth::bits8, 0, 1}; }
            case pfnc::BayerBG8:        { return Format{Layout::bayer, Depth::bits8, 1, 1}; }
            case pfnc::BayerRG10:       { return Format{Layout::bayer, Depth::bits10, 0, 0}; }
            case pfnc::BayerGR10:       { return Format{Layout::bayer, Depth::bits10, 1, 0}; }
            case pfnc::BayerGB10:       { return Format{Layout::bayer, Depth::bits10, 0, 1}; }
            case pfnc::BayerBG10:       { return Format{Layout::bayer, Depth::bits10, 1, 1}; }
            case pfnc::BayerRG12:       { return Format{Layout::bayer, Depth::bits12, 0, 0}; }
            case pfnc::BayerGR12:       { return Format{Layout::bayer, Depth::bits12, 1, 0}; }
            case pfnc::BayerGB12:       { return Format{Layout::bayer, Depth::bits12, 0, 1}; }
            case pfnc::BayerBG12:       { return Format{Layout::bayer, Depth::bits12, 1, 1}; }
            case pfnc::BayerRG16:       { return Format{Layout::bayer, Depth::bits16, 0, 0}; }
            case pfnc::BayerGR16:       { return Format{Layout::bayer, Depth::bits16, 1, 0}; }
            case pfnc::BayerGB16:       { return Format{Layout::bayer, Depth::bits16, 0, 1}; }
            case pfnc::BayerBG16:       { return Format{Layout::bayer, Depth::bits16, 1, 1}; }
            case pfnc::BayerRG12Packed: { return Format{Layout::bayer, Depth::packed12, 0, 0}; }
            case pfnc::BayerGR12Packed: { return Format{Layout::bayer, Depth::packed12, 1, 0}; }
            case pfnc::BayerGB12Packed: { return Format{Layout::bayer, Depth::packed12, 0, 1}; }
            case pfnc::BayerBG12Packed: { return Format{Layout::bayer, Depth::packed12, 1, 1}; }
            case pfnc::YUV422_8:        { return Format{Layout::yuyv, Depth::bits8, 0, 0}; }
            case pfnc::YUV422_8_UYVY:   { return Format{Layout::uyvy, Depth::bits8, 0, 0}; }
            case pfnc::Coord3D_C16:     { return Format{Layout::depth, Depth::bits16, 0, 0}; }
            case pfnc::JPEG:            { return Format{Layout::jpeg, Depth::bits8, 0, 0}; }
            default:                    { return make_unexpected(Errc::not_implemented); }
        }
    }

    bool gamma_encoded(Layout layout)
    {
        return layout == Layout::yuyv or layout == Layout::uyvy or layout == Layout::jpeg;
    }

    std::size_t line_bytes(Format format, uint32_t width)
    {
        std::size_t const samples = std::size_t{width} * channels(format.layout);
        switch (format.depth)
        {
            case Depth::bits8:    { return samples; }
            case Depth::bits10:   { return samples * 2; }
            case Depth::bits12:   { return samples * 2; }
            case Depth::bits16:   { return samples * 2; }
            case Depth::packed12: { return (samples * 3 + 1) / 2; }
        }
        return samples;
    }

    result<Format> image_format(Frame const& frame)
    {
        auto format = format_of(frame.pixel_format);
        if (not format)
        {
            return format;
        }
        if (frame.width == 0 or frame.height == 0)
        {
            return make_unexpected(Errc::out_of_range);
        }
        if (format->layout == Layout::jpeg)
        {
            if (frame.size == 0)
            {
                return make_unexpected(Errc::out_of_range);
            }
            return format;
        }
        // Counts lines rather than multiplying: a leader's width and height may be anything.
        std::size_t const line = line_bytes(*format, frame.width);
        std::size_t const stride = line + frame.padding_x;
        if (frame.size < line or (frame.size - line) / stride < frame.height - 1)
        {
            return make_unexpected(Errc::out_of_range);
        }
        return format;
    }

    void unpack12(Frame const& frame, std::vector<uint16_t>& samples)
    {
        std::size_t const width = frame.width;
        std::size_t const height = frame.height;
        std::size_t const stride = (width * 3 + 1) / 2 + frame.padding_x;
        samples.resize(width * height);
        uint16_t* out = samples.data();
        for (std::size_t y = 0; y < height; ++y)
        {
            uint8_t const* pair = frame.buffer.data() + y * stride;
            std::size_t x = 0;
            for (; x + 1 < width; x += 2)
            {
                *out++ = static_cast<uint16_t>(packed12(pair, 0));
                *out++ = static_cast<uint16_t>(packed12(pair, 1));
                pair += 3;
            }
            if (x < width)
            {
                *out++ = static_cast<uint16_t>(packed12(pair, 0));
            }
        }
    }

    result<double> mean_level(Frame const& frame)
    {
        auto format = image_format(frame);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        if (format->layout == Layout::depth or format->layout == Layout::jpeg)
        {
            return make_unexpected(Errc::not_implemented);
        }
        Samples const samples{frame, *format};
        std::size_t line = std::size_t{frame.width} * channels(format->layout);
        std::size_t stride = 1;
        std::size_t luma = 0;
        if (format->layout == Layout::yuyv or format->layout == Layout::uyvy)
        {
            line = frame.width;
            stride = 2;
            if (format->layout == Layout::uyvy)
            {
                luma = 1;
            }
        }
        uint64_t sum = 0;
        uint64_t count = 0;
        // An odd step reaches every position of a Bayer cell and every channel of an RGB pixel.
        for (std::size_t y = 0; y < frame.height; y += 7)
        {
            for (std::size_t x = 0; x < line; x += 7)
            {
                sum += static_cast<uint64_t>(samples.at(x * stride + luma, y));
                ++count;
            }
        }
        return static_cast<double>(sum) / static_cast<double>(count) / full_scale(format->depth);
    }

    result<std::array<double, 3>> channel_means(Frame const& frame, Region region)
    {
        auto format = image_format(frame);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        if (format->layout != Layout::bayer)
        {
            return make_unexpected(Errc::not_implemented);
        }
        Samples const samples{frame, *format};
        std::size_t const red_x = static_cast<std::size_t>(format->red_x);
        std::size_t const red_y = static_cast<std::size_t>(format->red_y);
        uint64_t red = 0;
        uint64_t green = 0;
        uint64_t blue = 0;
        uint64_t cells = 0;
        // Cells start on even coordinates, where the format's Bayer phase holds. About 128 cells along x at most.
        std::size_t const step = std::max<std::size_t>(1, region.width / 256) * 2;
        std::size_t const right = std::min<std::size_t>(std::size_t{region.x} + region.width, frame.width);
        std::size_t const bottom = std::min<std::size_t>(std::size_t{region.y} + region.height, frame.height);
        for (std::size_t y = region.y & ~uint32_t{1}; y + 1 < bottom; y += step)
        {
            for (std::size_t x = region.x & ~uint32_t{1}; x + 1 < right; x += step)
            {
                red += static_cast<uint64_t>(samples.at(x + red_x, y + red_y));
                blue += static_cast<uint64_t>(samples.at(x + 1 - red_x, y + 1 - red_y));
                green += static_cast<uint64_t>(samples.at(x + 1 - red_x, y + red_y) + samples.at(x + red_x, y + 1 - red_y));
                ++cells;
            }
        }
        if (cells == 0)
        {
            return make_unexpected(Errc::out_of_range);
        }
        double const scale = static_cast<double>(cells) * full_scale(format->depth);
        return std::array<double, 3>{red / scale, green / scale / 2.0, blue / scale};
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
