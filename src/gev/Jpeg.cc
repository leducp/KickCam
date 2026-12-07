#include <cstring>

#include "kickcam/bytes.h"
#include "gev/Jpeg.h"

namespace kickcam::gev::jpeg
{
    namespace
    {
        constexpr uint8_t MARKER = 0xFF;
        constexpr uint8_t SOI = 0xD8;
        constexpr uint8_t EOI = 0xD9;
        constexpr uint8_t SOS = 0xDA;
        constexpr uint8_t RST0 = 0xD0;
        constexpr uint8_t RST7 = 0xD7;
        constexpr uint8_t TEM = 0x01;
        constexpr uint8_t STUFFED = 0x00;

        constexpr std::size_t FRAME_HEADER_SIZE = 6;

        bool restart(uint8_t marker)
        {
            return marker >= RST0 and marker <= RST7;
        }

        // DHT (C4), JPG (C8) and DAC (CC) share the range of SOF0 to SOF15.
        bool frame_header(uint8_t marker)
        {
            return marker >= 0xC0 and marker <= 0xCF and marker != 0xC4 and marker != 0xC8 and marker != 0xCC;
        }

        // The offset of the marker that ends the entropy-coded data starting at `at`, or the size of data without one.
        std::size_t skip_entropy_coded(std::span<uint8_t const> data, std::size_t at)
        {
            while (at < data.size())
            {
                auto const* found = static_cast<uint8_t const*>(std::memchr(data.data() + at, MARKER, data.size() - at));
                if (found == nullptr)
                {
                    break;
                }
                at = static_cast<std::size_t>(found - data.data());
                if (at + 1 >= data.size())
                {
                    break;
                }
                uint8_t const next = data[at + 1];
                if (next == MARKER)
                {
                    at += 1;
                }
                else if (next == STUFFED or restart(next))
                {
                    at += 2;
                }
                else
                {
                    return at;
                }
            }
            return data.size();
        }
    }

    result<Image> parse(std::span<uint8_t const> data, Scan scan)
    {
        if (data.size() < 2 or data[0] != MARKER or data[1] != SOI)
        {
            return make_unexpected(Errc::protocol_error);
        }
        Image image{};
        std::size_t at = 2;
        while (true)
        {
            // Fill bytes may precede any marker.
            while (at + 1 < data.size() and data[at] == MARKER and data[at + 1] == MARKER)
            {
                ++at;
            }
            if (at + 2 > data.size() or data[at] != MARKER)
            {
                return make_unexpected(Errc::protocol_error);
            }
            uint8_t const marker = data[at + 1];
            at += 2;
            if ((marker == EOI or marker == SOS) and image.components == 0)
            {
                return make_unexpected(Errc::protocol_error);
            }
            if (marker == EOI)
            {
                image.size = at;
                return image;
            }
            if (restart(marker) or marker == TEM)
            {
                continue;
            }
            std::size_t length = 0;
            if (at + 2 <= data.size())
            {
                length = load<std::endian::big, uint16_t>(&data[at]);
            }
            if (length < 2 or at + length > data.size())
            {
                return make_unexpected(Errc::protocol_error);
            }
            auto const segment = data.subspan(at + 2, length - 2);
            at += length;
            if (frame_header(marker) and image.components == 0)
            {
                if (segment.size() < FRAME_HEADER_SIZE)
                {
                    return make_unexpected(Errc::protocol_error);
                }
                image.height = load<std::endian::big, uint16_t>(&segment[1]);
                image.width = load<std::endian::big, uint16_t>(&segment[3]);
                image.components = segment[5];
                if (image.width == 0 or image.height == 0 or image.components == 0)
                {
                    return make_unexpected(Errc::protocol_error);
                }
                if (scan == Scan::headers)
                {
                    image.size = data.size();
                    return image;
                }
            }
            if (marker == SOS)
            {
                at = skip_entropy_coded(data, at);
            }
        }
    }
}
