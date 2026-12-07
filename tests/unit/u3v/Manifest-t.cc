#include <gtest/gtest.h>

#include <algorithm>
#include <limits>
#include <string>
#include <string_view>

#include "MemoryPort.h"
#include "ZipWriter.h"
#include "Zip.h"
#include "kickcam/Error.h"
#include "kickcam/bytes.h"
#include "u3v/Manifest.h"

using namespace kickcam;
using namespace kickcam::u3v;

namespace
{
    constexpr uint64_t TABLE = 0x100;
    constexpr uint64_t FILES = 0x2000;

    // GenCP manifest words: type in bits 0-2, format in 10-15, schema minor in 16-23, major in 24-31.
    constexpr uint32_t XML_1_0 = 0x01000000;
    constexpr uint32_t XML_1_1 = 0x01010000;
    constexpr uint32_t ZIP_1_1 = 0x01010400;

    class Manifest : public testing::Test
    {
    protected:
        Manifest()
        {
            port.memory = std::vector<uint8_t>(0x3000);
        }

        void put(uint64_t address, uint64_t value, std::size_t size)
        {
            store<std::endian::little>(std::span{port.memory}.subspan(address, size), value);
        }

        // An entry at index k pointing at bytes stored at FILES + 0x100 k.
        void entry(uint64_t k, uint32_t version, uint32_t word, std::string_view file)
        {
            uint64_t const at = TABLE + 8 + 64 * k;
            put(at, version, 4);
            put(at + 4, word, 4);
            put(at + 8, FILES + 0x100 * k, 8);
            put(at + 16, file.size(), 8);
            std::ranges::copy(file, port.memory.begin() + static_cast<std::ptrdiff_t>(FILES + 0x100 * k));
            count = std::max(count, k + 1);
            put(TABLE, count, 8);
        }

        genapi::MemoryPort port;
        uint64_t count{0};
    };
}

TEST_F(Manifest, ChoosesTheHighestSchemaMinorThenFileVersion)
{
    entry(0, 0x01000000, XML_1_0, "A");
    entry(1, 0x02000000, XML_1_1, "B");
    entry(2, 0x03000000, XML_1_1, "C");
    entry(3, 0x09000000, XML_1_0, "D");
    EXPECT_EQ(read_xml(port, TABLE), "C");
}

TEST_F(Manifest, SkipsEntriesThatDoNotQualify)
{
    entry(0, 0x01000000, XML_1_0, "plain");
    entry(1, 0x09000000, XML_1_1 | 1, "buffer XML");
    entry(2, 0x09000000, XML_1_1 | 2 << 10, "format 2");
    entry(3, 0x09000000, 0x02010000, "schema 2");
    entry(4, 0x09000000, XML_1_1, "too large");
    put(TABLE + 8 + 64 * 4 + 16, MAX_XML_SIZE + 1, 8);
    entry(5, 0x09000000, XML_1_1, "wraps");
    put(TABLE + 8 + 64 * 5 + 8, std::numeric_limits<uint64_t>::max() - 2, 8);
    EXPECT_EQ(read_xml(port, TABLE), "plain");

    put(TABLE + 8 + 4, 0, 4);
    EXPECT_EQ(read_xml(port, TABLE).error(), Errc::invalid_xml);
    put(TABLE, 0, 8);
    EXPECT_EQ(read_xml(port, TABLE).error(), Errc::invalid_xml);
}

TEST_F(Manifest, UnzipsAZippedEntry)
{
    std::vector<uint8_t> const archive = zip("camera.xml", "<RegisterDescription/>");
    entry(0, 0x01000000, ZIP_1_1, {reinterpret_cast<char const*>(archive.data()), archive.size()});
    EXPECT_EQ(read_xml(port, TABLE), "<RegisterDescription/>");
}

TEST_F(Manifest, ReadsEntriesUpToTheCap)
{
    put(TABLE, std::numeric_limits<uint64_t>::max(), 8);
    uint64_t const last = TABLE + 8 + 64 * (MAX_MANIFEST_ENTRIES - 1);
    put(last + 4, XML_1_1, 4);
    put(last + 8, 0, 8);
    put(last + 16, 1, 8);
    EXPECT_TRUE(read_xml(port, TABLE));
    EXPECT_EQ(port.reads, 1 + static_cast<int>(MAX_MANIFEST_ENTRIES) + 1);

    std::ranges::copy(port.load(last, 64), port.memory.begin() + static_cast<std::ptrdiff_t>(last + 64));
    put(last + 4, 0, 4);
    EXPECT_EQ(read_xml(port, TABLE).error(), Errc::invalid_xml);
}

TEST_F(Manifest, RejectsATableThatWraps)
{
    struct Full : genapi::Port
    {
        result<void> read(uint64_t, std::span<uint8_t> data) override
        {
            std::ranges::fill(data, 0xFF);
            return {};
        }

        result<void> write(uint64_t, std::span<uint8_t const>) override
        {
            return {};
        }
    } full;
    EXPECT_EQ(read_xml(full, std::numeric_limits<uint64_t>::max() - 64 * MAX_MANIFEST_ENTRIES).error(), Errc::protocol_error);
}

TEST_F(Manifest, ReportsAFailedRead)
{
    entry(0, 0x01000000, XML_1_0, "A");
    port.failure = Errc::timeout;
    EXPECT_EQ(read_xml(port, TABLE).error(), Errc::timeout);
}
