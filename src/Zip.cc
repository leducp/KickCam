#define ZLIB_CONST
#include <zlib.h>

#include <algorithm>

#include "kickcam/Error.h"
#include "kickcam/bytes.h"
#include "Zip.h"

namespace kickcam
{
    namespace
    {
        constexpr uint32_t LOCAL_HEADER = 0x04034B50;
        constexpr uint32_t DIRECTORY_ENTRY = 0x02014B50;
        constexpr uint32_t END_OF_DIRECTORY = 0x06054B50;
        constexpr std::size_t LOCAL_HEADER_SIZE = 30;
        constexpr std::size_t DIRECTORY_ENTRY_SIZE = 46;
        constexpr std::size_t END_OF_DIRECTORY_SIZE = 22;
        constexpr std::size_t MAX_COMMENT = 0xFFFF;
        constexpr uint16_t STORED = 0;
        constexpr uint16_t DEFLATED = 8;
    }

    std::expected<std::string, std::error_code> unzip(std::span<uint8_t const> archive)
    {
        if (archive.size() < END_OF_DIRECTORY_SIZE)
        {
            return make_unexpected(Errc::invalid_archive);
        }

        // The end record closes the archive, followed only by its comment, which may itself hold the signature.
        std::size_t const last = archive.size() - END_OF_DIRECTORY_SIZE;
        std::size_t const first = last - std::min(last, MAX_COMMENT);
        std::size_t end = last;
        while (load<std::endian::little, uint32_t>(&archive[end]) != END_OF_DIRECTORY or end + END_OF_DIRECTORY_SIZE + load<std::endian::little, uint16_t>(&archive[end + 20]) != archive.size())
        {
            if (end == first)
            {
                return make_unexpected(Errc::invalid_archive);
            }
            --end;
        }

        // Sizes come from the directory: the local header may leave them to a trailing data descriptor.
        std::size_t const entry = load<std::endian::little, uint32_t>(&archive[end + 16]);
        if (entry + DIRECTORY_ENTRY_SIZE > archive.size() or load<std::endian::little, uint32_t>(&archive[entry]) != DIRECTORY_ENTRY)
        {
            return make_unexpected(Errc::invalid_archive);
        }
        uint16_t const method = load<std::endian::little, uint16_t>(&archive[entry + 10]);
        uint32_t const crc = load<std::endian::little, uint32_t>(&archive[entry + 16]);
        std::size_t const compressed_size = load<std::endian::little, uint32_t>(&archive[entry + 20]);
        std::size_t const size = load<std::endian::little, uint32_t>(&archive[entry + 24]);
        std::size_t const local = load<std::endian::little, uint32_t>(&archive[entry + 42]);

        if (local + LOCAL_HEADER_SIZE > archive.size() or load<std::endian::little, uint32_t>(&archive[local]) != LOCAL_HEADER)
        {
            return make_unexpected(Errc::invalid_archive);
        }
        std::size_t const data = local + LOCAL_HEADER_SIZE + load<std::endian::little, uint16_t>(&archive[local + 26]) + load<std::endian::little, uint16_t>(&archive[local + 28]);
        if (data + compressed_size > archive.size())
        {
            return make_unexpected(Errc::invalid_archive);
        }
        auto const compressed = archive.subspan(data, compressed_size);
        bool const stored = method == STORED and compressed_size == size;
        if (size > MAX_XML_SIZE or (not stored and method != DEFLATED))
        {
            return make_unexpected(Errc::invalid_archive);
        }

        std::string file(size, '\0');
        if (stored)
        {
            std::ranges::copy(compressed, file.begin());
        }
        else
        {
            z_stream stream{};
            if (::inflateInit2(&stream, -MAX_WBITS) != Z_OK)
            {
                return make_unexpected(Errc::invalid_archive);
            }
            stream.next_in = compressed.data();
            stream.avail_in = static_cast<uInt>(compressed.size());
            stream.next_out = reinterpret_cast<Bytef*>(file.data());
            stream.avail_out = static_cast<uInt>(file.size());
            int const result = ::inflate(&stream, Z_FINISH);
            uLong const produced = stream.total_out;
            ::inflateEnd(&stream);
            if (result != Z_STREAM_END or produced != file.size())
            {
                return make_unexpected(Errc::invalid_archive);
            }
        }

        if (::crc32(0, reinterpret_cast<Bytef const*>(file.data()), static_cast<uInt>(file.size())) != crc)
        {
            return make_unexpected(Errc::invalid_archive);
        }
        return file;
    }
}
