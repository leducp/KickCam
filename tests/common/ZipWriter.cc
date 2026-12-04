#include <zlib.h>

#include "kickcam/bytes.h"
#include "ZipWriter.h"

namespace kickcam
{
    namespace
    {
        template<std::unsigned_integral T>
        void append(std::vector<uint8_t>& out, T value)
        {
            out.resize(out.size() + sizeof(T));
            store<std::endian::little>(&out[out.size() - sizeof(T)], value);
        }

        void append(std::vector<uint8_t>& out, std::string_view text)
        {
            out.insert(out.end(), text.begin(), text.end());
        }

        std::vector<uint8_t> deflate_raw(std::string_view content)
        {
            z_stream stream{};
            deflateInit2(&stream, Z_BEST_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
            std::vector<uint8_t> out(deflateBound(&stream, static_cast<uLong>(content.size())));
            stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(content.data()));
            stream.avail_in = static_cast<uInt>(content.size());
            stream.next_out = out.data();
            stream.avail_out = static_cast<uInt>(out.size());
            deflate(&stream, Z_FINISH);
            out.resize(stream.total_out);
            deflateEnd(&stream);
            return out;
        }
    }

    std::vector<uint8_t> zip(std::string_view name, std::string_view content, ZipOptions options)
    {
        uint32_t const crc = static_cast<uint32_t>(crc32(0, reinterpret_cast<Bytef const*>(content.data()), static_cast<uInt>(content.size())));
        std::vector<uint8_t> data{content.begin(), content.end()};
        if (options.method == 8)
        {
            data = deflate_raw(content);
        }
        uint16_t flags = 0;
        if (options.descriptor)
        {
            flags = 1 << 3;
        }

        std::vector<uint8_t> out;
        append<uint32_t>(out, 0x04034B50);
        append<uint16_t>(out, 20);
        append<uint16_t>(out, flags);
        append<uint16_t>(out, options.method);
        append<uint32_t>(out, 0);
        if (options.descriptor)
        {
            append<uint32_t>(out, 0);
            append<uint32_t>(out, 0);
            append<uint32_t>(out, 0);
        }
        else
        {
            append<uint32_t>(out, crc);
            append<uint32_t>(out, static_cast<uint32_t>(data.size()));
            append<uint32_t>(out, static_cast<uint32_t>(content.size()));
        }
        append<uint16_t>(out, static_cast<uint32_t>(name.size()));
        append<uint16_t>(out, 0);
        append(out, name);
        out.insert(out.end(), data.begin(), data.end());
        if (options.descriptor)
        {
            append<uint32_t>(out, 0x08074B50);
            append<uint32_t>(out, crc);
            append<uint32_t>(out, static_cast<uint32_t>(data.size()));
            append<uint32_t>(out, static_cast<uint32_t>(content.size()));
        }

        uint32_t const directory = static_cast<uint32_t>(out.size());
        append<uint32_t>(out, 0x02014B50);
        append<uint16_t>(out, 20);
        append<uint16_t>(out, 20);
        append<uint16_t>(out, flags);
        append<uint16_t>(out, options.method);
        append<uint32_t>(out, 0);
        append<uint32_t>(out, crc);
        append<uint32_t>(out, static_cast<uint32_t>(data.size()));
        append<uint32_t>(out, static_cast<uint32_t>(content.size()));
        append<uint16_t>(out, static_cast<uint32_t>(name.size()));
        append<uint32_t>(out, 0);
        append<uint32_t>(out, 0);
        append<uint32_t>(out, 0);
        append<uint32_t>(out, 0);
        append(out, name);
        uint32_t const directory_size = static_cast<uint32_t>(out.size()) - directory;

        append<uint32_t>(out, 0x06054B50);
        append<uint32_t>(out, 0);
        append<uint16_t>(out, 1);
        append<uint16_t>(out, 1);
        append<uint32_t>(out, directory_size);
        append<uint32_t>(out, directory);
        append<uint16_t>(out, static_cast<uint32_t>(options.comment.size()));
        append(out, options.comment);
        return out;
    }
}
