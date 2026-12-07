#include "kickcam/processing/Format.h"

#include <bit>
#include <cstring>
#include <numeric>

#include "kickcam/PixelFormat.h"

namespace kickcam::processing
{
    namespace
    {
        // Bits per sample of a PFNC packed depth, else 0.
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

        // Groups of G samples in N * G / 8 bytes, each a little-endian word holding sample k at bit k * N.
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
            std::size_t i = 0;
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
            case pfnc::YUV422_8:        { return Format{Layout::yuyv, Depth::bits8, 0, 0}; }
            case pfnc::YUV422_8_UYVY:   { return Format{Layout::uyvy, Depth::bits8, 0, 0}; }
            case pfnc::YCbCr422_8:      { return Format{Layout::yuyv, Depth::bits8, 0, 0, true}; }
            case pfnc::YCbCr601_422_8:  { return Format{Layout::yuyv, Depth::bits8, 0, 0}; }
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
        if (frame.width % alignment(format->depth) != 0)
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
}
