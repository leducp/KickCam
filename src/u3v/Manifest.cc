#include <array>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include "Zip.h"
#include "kickcam/bytes.h"
#include "u3v/Manifest.h"

namespace kickcam::u3v
{
    namespace
    {
        constexpr uint64_t ENTRY_SIZE = 64;

        struct Entry
        {
            uint32_t version;
            uint32_t word; // type in bits 0-2, format in 10-15, schema minor in 16-23, major in 24-31
            uint64_t address;
            uint64_t size;

            uint32_t format() const
            {
                return (word >> 10) & 0x3F;
            }

            uint32_t schema_minor() const
            {
                return (word >> 16) & 0xFF;
            }

            bool qualifies() const
            {
                return (word & 0x7) == 0 and format() <= 1 and (word >> 24) == 1 and size <= MAX_XML_SIZE
                       and size <= std::numeric_limits<uint64_t>::max() - address;
            }
        };
    }

    result<std::string> read_xml(genapi::Port& port, uint64_t table)
    {
        std::array<uint8_t, ENTRY_SIZE> bytes{};
        auto done = port.read(table, std::span{bytes}.first(8));
        if (not done)
        {
            return std::unexpected(done.error());
        }
        uint64_t const count = std::min(load<std::endian::little>(std::span{bytes}.first(8)), MAX_MANIFEST_ENTRIES);
        if (table > std::numeric_limits<uint64_t>::max() - 8 - ENTRY_SIZE * count)
        {
            return make_unexpected(Errc::protocol_error);
        }

        std::optional<Entry> best;
        for (uint64_t k = 0; k < count; ++k)
        {
            done = port.read(table + 8 + ENTRY_SIZE * k, bytes);
            if (not done)
            {
                return std::unexpected(done.error());
            }
            Entry const entry{load<std::endian::little, uint32_t>(bytes.data()), load<std::endian::little, uint32_t>(bytes.data() + 4),
                              load<std::endian::little, uint64_t>(bytes.data() + 8), load<std::endian::little, uint64_t>(bytes.data() + 16)};
            if (entry.qualifies()
                and (not best or std::pair{entry.schema_minor(), entry.version} > std::pair{best->schema_minor(), best->version}))
            {
                best = entry;
            }
        }
        if (not best)
        {
            return make_unexpected(Errc::invalid_xml);
        }

        done = port.prefetch(best->address, best->size);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        std::vector<uint8_t> file(best->size);
        done = port.read(best->address, file);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        if (best->format() == 1)
        {
            return unzip(file);
        }
        return std::string{file.begin(), file.end()};
    }
}
