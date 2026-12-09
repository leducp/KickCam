#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "kickcam/Error.h"
#include "kickcam/Xml.h"
#include "ChunkedReads.h"
#include "Zip.h"
#include "ZipWriter.h"
#include "genapi/helpers.h"

using namespace kickcam;
using namespace kickcam::genapi;

namespace
{
    std::string const XML = "<?xml version=\"1.0\"?>\n<RegisterDescription/>\n";

    class XmlTest : public testing::Test
    {
    protected:
        void store(uint64_t address, std::span<uint8_t const> bytes)
        {
            port.memory.resize(std::max<std::size_t>(port.memory.size(), address + bytes.size()));
            std::ranges::copy(bytes, port.memory.begin() + static_cast<std::ptrdiff_t>(address));
        }

        void store(uint64_t address, std::string_view text)
        {
            store(address, std::span{reinterpret_cast<uint8_t const*>(text.data()), text.size()});
        }

        std::filesystem::path write_file(std::string_view name, std::span<uint8_t const> bytes)
        {
            auto const path = std::filesystem::path{testing::TempDir()} / name;
            std::ofstream{path, std::ios::binary}.write(reinterpret_cast<char const*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            return path;
        }

        MemoryPort port;
    };

    // Counts the reads that reach ChunkedReads: each one comes with a destination of its full size.
    class CountedReads final : public Port
    {
    public:
        CountedReads(Port& device, std::size_t chunk)
            : chunked{device, chunk}
        {
        }

        result<void> read(uint64_t address, std::span<uint8_t> data) override
        {
            ++reads;
            return chunked.read(address, data);
        }

        result<void> write(uint64_t address, std::span<uint8_t const> data) override
        {
            return chunked.write(address, data);
        }

        result<void> prefetch(uint64_t address, std::size_t size) override
        {
            return chunked.prefetch(address, size);
        }

        ChunkedReads chunked;
        int reads = 0;
    };
}

TEST_F(XmlTest, ReadsALocalFile)
{
    store(0x100, XML);
    EXPECT_EQ(read_xml(port, std::format("Local:device.xml;100;{:x}", XML.size())), XML);
}

TEST_F(XmlTest, AcceptsTheUrlFormsDevicesUse)
{
    store(0x100, XML);
    EXPECT_EQ(read_xml(port, std::format("local:///device.xml;0x100;0x{:X}?SchemaVersion=1.1.0", XML.size())), XML);
    EXPECT_EQ(read_xml(port, std::format("LOCAL:device.xml; 100; {:x}", XML.size())), XML);
}

TEST_F(XmlTest, UnzipsAZippedLocalFile)
{
    auto const archive = zip("device.xml", XML);
    store(0x1000, archive);
    EXPECT_EQ(read_xml(port, std::format("Local:GE_C_240724.zip;1000;{:x}", archive.size())), XML);
    EXPECT_EQ(read_xml(port, std::format("Local:DEVICE.ZIP;1000;{:x}", archive.size())), XML);
}

TEST_F(XmlTest, AllocatesALocalFileOnceItsChunksAreRead)
{
    store(0x100, XML);
    CountedReads counted{port, 8};
    result<std::string> xml = make_unexpected(Errc::again);
    std::size_t runs = 0;
    while (not xml and xml.error() == Errc::again)
    {
        counted.chunked.rerun();
        xml = read_xml(counted, std::format("Local:device.xml;100;{:x}", XML.size()));
        ++runs;
    }
    EXPECT_EQ(xml, XML);
    EXPECT_EQ(runs, (XML.size() + 7) / 8);
    EXPECT_EQ(counted.reads, 1);
}

TEST_F(XmlTest, ReadsAHostFile)
{
    std::span const text{reinterpret_cast<uint8_t const*>(XML.data()), XML.size()};
    auto const plain = write_file("kickcam-device.xml", text);
    EXPECT_EQ(read_xml(port, "File://" + plain.string()), XML);
    EXPECT_EQ(read_xml(port, "file:" + plain.string()), XML);

    auto const zipped = write_file("kickcam-device.zip", zip("device.xml", XML));
    EXPECT_EQ(read_xml(port, "File://" + zipped.string() + "?SchemaVersion=1.0.0"), XML);

    EXPECT_EQ(read_xml(port, "File://localhost" + plain.string()), XML);

    EXPECT_EQ(error_of(read_xml(port, "File:///no/such/kickcam.xml")), std::errc::no_such_file_or_directory);
    EXPECT_EQ(error_of(read_xml(port, "File://" + std::filesystem::path{testing::TempDir()}.string())), std::errc::no_such_file_or_directory);
    EXPECT_EQ(error_of(read_xml(port, "File://camera" + plain.string())), Errc::invalid_url);
}

TEST_F(XmlTest, CapsAHostFile)
{
    auto const huge = std::filesystem::path{testing::TempDir()} / "kickcam-huge.xml";
    std::ofstream{huge}.close();
    std::filesystem::resize_file(huge, MAX_XML_SIZE + 1);
    EXPECT_EQ(error_of(read_xml(port, "File://" + huge.string())), Errc::invalid_xml);
    std::filesystem::remove(huge);
}

TEST_F(XmlTest, RejectsMalformedUrls)
{
    for (std::string_view url : {"GE_C_240724.zip", "Local:device.xml;100", "Local:;100;10", "Local:device.xml;zz;10",
                                 "Local:device.xml;100;", "Local:device.xml;100;0", "Local:device.xml;0;8000000", "Ftp:device.xml", ""})
    {
        EXPECT_EQ(error_of(read_xml(port, url)), Errc::invalid_url) << url;
    }
}

TEST_F(XmlTest, LeavesHttpUnimplemented)
{
    EXPECT_EQ(error_of(read_xml(port, "http://camera/device.xml")), Errc::not_implemented);
}

TEST_F(XmlTest, PortErrorsPropagate)
{
    port.failure = Errc::timeout;
    EXPECT_EQ(error_of(read_xml(port, "Local:device.xml;0;10")), Errc::timeout);
}
