#include "kickcam/processing/Format.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <numeric>

#include "kickcam/PixelFormat.h"

namespace kickcam::processing
{
    namespace
    {
        uint32_t packed_bits(Depth depth)
        {
            switch (depth)
            {
                case Depth::packed10p: { return 10; }
                case Depth::packed12p: { return 12; }
                case Depth::packed14p: { return 14; }
                default:               { return 0; }
            }
        }

        // PFNC packed sample k starts at bit k * N in the little-endian group.
        template<std::size_t N>
        void unpack_packed(uint8_t const* line, std::size_t count, uint16_t* samples)
        {
            static_assert(std::endian::native == std::endian::little);
            constexpr std::size_t G = 8 / std::gcd(N, std::size_t{8});
            constexpr std::size_t BYTES = N * G / 8;
            auto split = [samples](uint64_t word, std::size_t first, std::size_t n)
            {
                for (std::size_t k = 0; k < n; ++k)
                {
                    samples[first + k] = static_cast<uint16_t>((word >> (k * N)) & ((1u << N) - 1));
                }
            };
            // GCC calls the library for a memcpy of 3, 5 or 7 bytes: 8-byte loads while the line holds them.
            constexpr std::size_t WIDE = G * (64 / (N * G));
            std::size_t const bytes = (count * N + 7) / 8;
            std::size_t i = 0;
            for (; i + WIDE <= count and i / G * BYTES + 8 <= bytes; i += WIDE)
            {
                uint64_t word;
                std::memcpy(&word, line + i / G * BYTES, sizeof(word));
                split(word, i, WIDE);
            }
            for (; i + G <= count; i += G)
            {
                uint64_t word = 0;
                std::memcpy(&word, line + i / G * BYTES, BYTES);
                split(word, i, G);
            }
            if (i < count)
            {
                uint64_t word = 0;
                std::memcpy(&word, line + i / G * BYTES, ((count - i) * N + 7) / 8);
                split(word, i, count - i);
            }
        }

        template<std::size_t N>
        void pack_packed(uint16_t const* samples, std::size_t count, uint8_t* line)
        {
            static_assert(std::endian::native == std::endian::little);
            constexpr std::size_t G = 8 / std::gcd(N, std::size_t{8});
            constexpr std::size_t BYTES = N * G / 8;
            auto join = [samples](std::size_t first, std::size_t n)
            {
                uint64_t word = 0;
                for (std::size_t k = 0; k < n; ++k)
                {
                    word |= uint64_t{samples[first + k]} << (k * N);
                }
                return word;
            };
            std::size_t i = 0;
            for (; i + G <= count; i += G)
            {
                uint64_t const word = join(i, G);
                std::memcpy(line + i / G * BYTES, &word, BYTES);
            }
            if (i < count)
            {
                uint64_t const word = join(i, count - i);
                std::memcpy(line + i / G * BYTES, &word, ((count - i) * N + 7) / 8);
            }
        }
    }

    uint32_t full_scale(Depth depth)
    {
        switch (depth)
        {
            case Depth::bits8:     { return 255; }
            case Depth::bits10:    { return 1023; }
            case Depth::bits12:    { return 4095; }
            case Depth::bits16:    { return 65535; }
            case Depth::packed12:  { return 4095; }
            case Depth::packed10p: { return 1023; }
            case Depth::packed12p: { return 4095; }
            case Depth::packed14p: { return 16383; }
        }
        return 255;
    }

    uint32_t alignment(Depth depth)
    {
        uint32_t const bits = packed_bits(depth);
        if (bits == 0)
        {
            return 1;
        }
        return 8 / std::gcd(bits, 8u);
    }

    result<Format> format_of(uint32_t pixel_format)
    {
        switch (pixel_format)
        {
            case pfnc::Mono8:           { return Format{Layout::mono, Depth::bits8, 0, 0}; }
            case pfnc::Mono10:          { return Format{Layout::mono, Depth::bits10, 0, 0}; }
            case pfnc::Mono12:          { return Format{Layout::mono, Depth::bits12, 0, 0}; }
            case pfnc::Mono16:          { return Format{Layout::mono, Depth::bits16, 0, 0}; }
            case pfnc::Mono10p:         { return Format{Layout::mono, Depth::packed10p, 0, 0}; }
            case pfnc::Mono12p:         { return Format{Layout::mono, Depth::packed12p, 0, 0}; }
            case pfnc::Mono14p:         { return Format{Layout::mono, Depth::packed14p, 0, 0}; }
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
            case pfnc::BayerRG10p:      { return Format{Layout::bayer, Depth::packed10p, 0, 0}; }
            case pfnc::BayerGR10p:      { return Format{Layout::bayer, Depth::packed10p, 1, 0}; }
            case pfnc::BayerGB10p:      { return Format{Layout::bayer, Depth::packed10p, 0, 1}; }
            case pfnc::BayerBG10p:      { return Format{Layout::bayer, Depth::packed10p, 1, 1}; }
            case pfnc::BayerRG12p:      { return Format{Layout::bayer, Depth::packed12p, 0, 0}; }
            case pfnc::BayerGR12p:      { return Format{Layout::bayer, Depth::packed12p, 1, 0}; }
            case pfnc::BayerGB12p:      { return Format{Layout::bayer, Depth::packed12p, 0, 1}; }
            case pfnc::BayerBG12p:      { return Format{Layout::bayer, Depth::packed12p, 1, 1}; }
            case pfnc::BayerRG12Packed: { return Format{Layout::bayer, Depth::packed12, 0, 0}; }
            case pfnc::BayerGR12Packed: { return Format{Layout::bayer, Depth::packed12, 1, 0}; }
            case pfnc::BayerGB12Packed: { return Format{Layout::bayer, Depth::packed12, 0, 1}; }
            case pfnc::BayerBG12Packed: { return Format{Layout::bayer, Depth::packed12, 1, 1}; }
            case pfnc::YUV422_8:        { return Format{Layout::yuyv, Depth::bits8, 0, 0, true}; }
            case pfnc::YUV422_8_UYVY:   { return Format{Layout::uyvy, Depth::bits8, 0, 0, true}; }
            case pfnc::YCbCr422_8:      { return Format{Layout::yuyv, Depth::bits8, 0, 0, true}; }
            case pfnc::YCbCr601_422_8:  { return Format{Layout::yuyv, Depth::bits8, 0, 0}; }
            case pfnc::YCbCr601_422_8_CbYCrY: { return Format{Layout::uyvy, Depth::bits8, 0, 0}; }
            case pfnc::Coord3D_C16:     { return Format{Layout::depth, Depth::bits16, 0, 0}; }
            case pfnc::JPEG:            { return Format{Layout::jpeg, Depth::bits8, 0, 0}; }
            default:                    { return make_unexpected(Errc::not_implemented); }
        }
    }

    std::size_t line_bytes(Format format, uint32_t width)
    {
        std::size_t samples = width;
        if (format.layout == Layout::rgb or format.layout == Layout::bgr)
        {
            samples *= 3;
        }
        if (format.layout == Layout::yuyv or format.layout == Layout::uyvy)
        {
            samples *= 2;
        }
        switch (format.depth)
        {
            case Depth::bits8:    { return samples; }
            case Depth::bits10:   { return samples * 2; }
            case Depth::bits12:   { return samples * 2; }
            case Depth::bits16:   { return samples * 2; }
            case Depth::packed12: { return (samples * 3 + 1) / 2; }
            case Depth::packed10p:
            case Depth::packed12p:
            case Depth::packed14p:
            {
                return (samples * packed_bits(format.depth) + 7) / 8;
            }
        }
        return samples;
    }

    result<Format> image_format(uint32_t pixel_format, uint32_t width, uint32_t height)
    {
        auto format = format_of(pixel_format);
        if (not format)
        {
            return format;
        }
        if (width == 0 or height == 0 or (format->layout != Layout::jpeg and width % alignment(format->depth) != 0))
        {
            return make_unexpected(Errc::out_of_range);
        }
        return format;
    }

    result<Format> image_format(Frame const& frame)
    {
        auto format = image_format(frame.pixel_format, frame.width, frame.height);
        if (not format)
        {
            return format;
        }
        if (frame.size > frame.buffer.size())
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
        std::size_t const line = line_bytes(*format, frame.width);
        std::size_t const stride = line + frame.padding_x;
        if (frame.size < line or (frame.size - line) / stride < frame.height - 1)
        {
            return make_unexpected(Errc::out_of_range);
        }
        return format;
    }

    result<Frame> crop(Frame const& frame, Region region)
    {
        auto format = image_format(frame);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        if (format->layout == Layout::jpeg)
        {
            return make_unexpected(Errc::not_implemented);
        }
        if (region.width == 0 or region.height == 0 or region.x >= frame.width or region.y >= frame.height)
        {
            return make_unexpected(Errc::out_of_range);
        }
        uint32_t const group = alignment(format->depth);
        uint32_t const origin = std::lcm(group, 2u);
        uint32_t const x = region.x / origin * origin;
        uint32_t const y = region.y & ~uint32_t{1};
        uint32_t const right = static_cast<uint32_t>(std::min<uint64_t>(uint64_t{region.x} + region.width, frame.width));
        uint32_t const bottom = static_cast<uint32_t>(std::min<uint64_t>(uint64_t{region.y} + region.height, frame.height));
        if (x >= right or y >= bottom or right - x < group)
        {
            return make_unexpected(Errc::out_of_range);
        }
        std::size_t const stride = line_bytes(*format, frame.width) + frame.padding_x;
        std::size_t const offset = y * stride + line_bytes(*format, x);
        Frame cropped = frame;
        cropped.buffer = frame.buffer.subspan(offset);
        cropped.size = frame.size - offset;
        cropped.width = (right - x) / group * group;
        cropped.height = bottom - y;
        cropped.padding_x = static_cast<uint16_t>(stride - line_bytes(*format, cropped.width));
        if (cropped.padding_x != stride - line_bytes(*format, cropped.width))
        {
            return make_unexpected(Errc::out_of_range);
        }
        return cropped;
    }

    void unpack(Depth depth, uint8_t const* line, std::size_t count, uint16_t* samples)
    {
        switch (depth)
        {
            case Depth::bits8:
            {
                for (std::size_t i = 0; i < count; ++i)
                {
                    samples[i] = line[i];
                }
                return;
            }
            case Depth::bits10:
            case Depth::bits12:
            case Depth::bits16:
            {
                static_assert(std::endian::native == std::endian::little);
                uint16_t const mask = static_cast<uint16_t>(full_scale(depth));
                for (std::size_t i = 0; i < count; ++i)
                {
                    uint16_t sample;
                    std::memcpy(&sample, line + 2 * i, sizeof(sample));
                    samples[i] = sample & mask;
                }
                return;
            }
            case Depth::packed12:
            {
                // Three bytes per pair, the middle one holding the low bits of both.
                std::size_t const pairs = count / 2;
                for (std::size_t i = 0; i < pairs; ++i)
                {
                    uint8_t const* pair = line + 3 * i;
                    samples[2 * i] = static_cast<uint16_t>(pair[0] << 4 | (pair[1] & 0xF));
                    samples[2 * i + 1] = static_cast<uint16_t>(pair[2] << 4 | pair[1] >> 4);
                }
                if (count % 2 != 0)
                {
                    uint8_t const* pair = line + 3 * pairs;
                    samples[count - 1] = static_cast<uint16_t>(pair[0] << 4 | (pair[1] & 0xF));
                }
                return;
            }
            case Depth::packed10p: { unpack_packed<10>(line, count, samples); return; }
            case Depth::packed12p: { unpack_packed<12>(line, count, samples); return; }
            case Depth::packed14p: { unpack_packed<14>(line, count, samples); return; }
        }
    }

    void pack(Depth depth, uint16_t const* samples, std::size_t count, uint8_t* line)
    {
        switch (depth)
        {
            case Depth::bits8:
            {
                for (std::size_t i = 0; i < count; ++i)
                {
                    line[i] = static_cast<uint8_t>(samples[i]);
                }
                return;
            }
            case Depth::bits10:
            case Depth::bits12:
            case Depth::bits16:
            {
                static_assert(std::endian::native == std::endian::little);
                std::memcpy(line, samples, count * sizeof(uint16_t));
                return;
            }
            case Depth::packed12:
            {
                std::size_t const pairs = count / 2;
                for (std::size_t i = 0; i < pairs; ++i)
                {
                    uint16_t const first = samples[2 * i];
                    uint16_t const second = samples[2 * i + 1];
                    uint8_t* pair = line + 3 * i;
                    pair[0] = static_cast<uint8_t>(first >> 4);
                    pair[1] = static_cast<uint8_t>((first & 0xF) | (second & 0xF) << 4);
                    pair[2] = static_cast<uint8_t>(second >> 4);
                }
                if (count % 2 != 0)
                {
                    uint8_t* pair = line + 3 * pairs;
                    pair[0] = static_cast<uint8_t>(samples[count - 1] >> 4);
                    pair[1] = static_cast<uint8_t>(samples[count - 1] & 0xF);
                }
                return;
            }
            case Depth::packed10p: { pack_packed<10>(samples, count, line); return; }
            case Depth::packed12p: { pack_packed<12>(samples, count, line); return; }
            case Depth::packed14p: { pack_packed<14>(samples, count, line); return; }
        }
    }
}
