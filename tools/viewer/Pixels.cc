#include "Pixels.h"

#include <algorithm>
#include <cctype>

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
        int channels(Layout layout)
        {
            if (layout == Layout::rgb or layout == Layout::bgr)
            {
                return 3;
            }
            return 1;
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
                        uint8_t const* pair = line + x / 2 * 3;
                        if (x % 2 == 0)
                        {
                            return pair[0] << 4 | (pair[1] & 0xF);
                        }
                        return pair[2] << 4 | pair[1] >> 4;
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
            case 0x01080001: { return Format{Layout::mono, Depth::bits8, 0, 0}; }      // Mono8
            case 0x01100003: { return Format{Layout::mono, Depth::bits10, 0, 0}; }     // Mono10
            case 0x01100005: { return Format{Layout::mono, Depth::bits12, 0, 0}; }     // Mono12
            case 0x01100007: { return Format{Layout::mono, Depth::bits16, 0, 0}; }     // Mono16
            case 0x02180014: { return Format{Layout::rgb, Depth::bits8, 0, 0}; }       // RGB8
            case 0x02180015: { return Format{Layout::bgr, Depth::bits8, 0, 0}; }       // BGR8
            case 0x01080009: { return Format{Layout::bayer, Depth::bits8, 0, 0}; }     // BayerRG8
            case 0x01080008: { return Format{Layout::bayer, Depth::bits8, 1, 0}; }     // BayerGR8
            case 0x0108000A: { return Format{Layout::bayer, Depth::bits8, 0, 1}; }     // BayerGB8
            case 0x0108000B: { return Format{Layout::bayer, Depth::bits8, 1, 1}; }     // BayerBG8
            case 0x0110000D: { return Format{Layout::bayer, Depth::bits10, 0, 0}; }    // BayerRG10
            case 0x0110000C: { return Format{Layout::bayer, Depth::bits10, 1, 0}; }    // BayerGR10
            case 0x0110000E: { return Format{Layout::bayer, Depth::bits10, 0, 1}; }    // BayerGB10
            case 0x0110000F: { return Format{Layout::bayer, Depth::bits10, 1, 1}; }    // BayerBG10
            case 0x01100011: { return Format{Layout::bayer, Depth::bits12, 0, 0}; }    // BayerRG12
            case 0x01100010: { return Format{Layout::bayer, Depth::bits12, 1, 0}; }    // BayerGR12
            case 0x01100012: { return Format{Layout::bayer, Depth::bits12, 0, 1}; }    // BayerGB12
            case 0x01100013: { return Format{Layout::bayer, Depth::bits12, 1, 1}; }    // BayerBG12
            case 0x0110002F: { return Format{Layout::bayer, Depth::bits16, 0, 0}; }    // BayerRG16
            case 0x0110002E: { return Format{Layout::bayer, Depth::bits16, 1, 0}; }    // BayerGR16
            case 0x01100030: { return Format{Layout::bayer, Depth::bits16, 0, 1}; }    // BayerGB16
            case 0x01100031: { return Format{Layout::bayer, Depth::bits16, 1, 1}; }    // BayerBG16
            case 0x010C002B: { return Format{Layout::bayer, Depth::packed12, 0, 0}; }  // BayerRG12Packed
            case 0x010C002A: { return Format{Layout::bayer, Depth::packed12, 1, 0}; }  // BayerGR12Packed
            case 0x010C002C: { return Format{Layout::bayer, Depth::packed12, 0, 1}; }  // BayerGB12Packed
            case 0x010C002D: { return Format{Layout::bayer, Depth::packed12, 1, 1}; }  // BayerBG12Packed
            default:         { return make_unexpected(Errc::not_implemented); }
        }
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
                *out++ = static_cast<uint16_t>(pair[0] << 4 | (pair[1] & 0xF));
                *out++ = static_cast<uint16_t>(pair[2] << 4 | pair[1] >> 4);
                pair += 3;
            }
            if (x < width)
            {
                *out++ = static_cast<uint16_t>(pair[0] << 4 | (pair[1] & 0xF));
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
        Samples const samples{frame, *format};
        std::size_t const line = std::size_t{frame.width} * channels(format->layout);
        uint64_t sum = 0;
        uint64_t count = 0;
        // An odd step reaches every position of a Bayer cell and every channel of an RGB pixel.
        for (std::size_t y = 0; y < frame.height; y += 7)
        {
            for (std::size_t x = 0; x < line; x += 7)
            {
                sum += static_cast<uint64_t>(samples.at(x, y));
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
}

namespace kickcam::viewer
{
    std::string spaced(std::string_view name)
    {
        std::string text;
        for (std::size_t i = 0; i < name.size(); ++i)
        {
            if (i > 0)
            {
                bool const digit = std::isdigit(static_cast<unsigned char>(name[i])) != 0;
                bool const previous_digit = std::isdigit(static_cast<unsigned char>(name[i - 1])) != 0;
                bool const upper = std::isupper(static_cast<unsigned char>(name[i])) != 0;
                bool const previous_lower = std::islower(static_cast<unsigned char>(name[i - 1])) != 0;
                if (digit != previous_digit or (upper and previous_lower))
                {
                    text += ' ';
                }
            }
            text += name[i];
        }
        return text;
    }
}
