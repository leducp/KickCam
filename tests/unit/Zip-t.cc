#include <gtest/gtest.h>

#include "kickcam/Error.h"
#include "Zip.h"
#include "ZipWriter.h"

using namespace kickcam;

namespace
{
    std::string const XML = "<?xml version=\"1.0\"?>\n<RegisterDescription>" + std::string(2000, ' ') + "</RegisterDescription>\n";
}

TEST(Zip, InflatesADeflatedFile)
{
    auto const archive = zip("device.xml", XML);
    EXPECT_LT(archive.size(), XML.size());
    EXPECT_EQ(unzip(archive), XML);
}

TEST(Zip, CopiesAStoredFile)
{
    EXPECT_EQ(unzip(zip("device.xml", XML, {.method = 0})), XML);
}

TEST(Zip, TakesSizesFromTheDirectory)
{
    EXPECT_EQ(unzip(zip("device.xml", XML, {.descriptor = true})), XML);
}

TEST(Zip, FindsTheDirectoryBeforeAComment)
{
    EXPECT_EQ(unzip(zip("device.xml", XML, {.comment = "made by a camera vendor"})), XML);
}

TEST(Zip, SkipsASignatureInsideTheComment)
{
    EXPECT_EQ(unzip(zip("device.xml", XML, {.comment = "PK\x05\x06 is the end record signature"})), XML);
}

TEST(Zip, RejectsAFileLargerThanAnyXml)
{
    auto archive = zip("device.xml", XML);
    std::size_t const end = archive.size() - 22;
    std::size_t const entry = archive[end + 16] | (archive[end + 17] << 8);
    archive[entry + 27] = 0x10; // uncompressed size above 256 MiB
    EXPECT_EQ(unzip(archive).error(), Errc::invalid_archive);
}

TEST(Zip, RejectsMalformedArchives)
{
    auto archive = zip("device.xml", XML);

    auto corrupted = archive;
    corrupted[40] ^= 0xFF;
    EXPECT_EQ(unzip(corrupted).error(), Errc::invalid_archive);

    EXPECT_EQ(unzip(std::span{archive}.first(archive.size() - 30)).error(), Errc::invalid_archive);
    EXPECT_EQ(unzip(std::span{archive}.first(10)).error(), Errc::invalid_archive);

    std::vector<uint8_t> const text(100, 'x');
    EXPECT_EQ(unzip(text).error(), Errc::invalid_archive);
}

TEST(Zip, RejectsUnsupportedMethods)
{
    EXPECT_EQ(unzip(zip("device.xml", XML, {.method = 12})).error(), Errc::invalid_archive);
}
