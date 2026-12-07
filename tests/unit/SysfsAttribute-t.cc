#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "SysfsAttribute.h"

using namespace kickcam;
namespace fs = std::filesystem;

TEST(SysfsAttribute, NumbersAreWholeAttributes)
{
    fs::path const directory = fs::path{testing::TempDir()} / "kickcam-sysfs-attribute";
    fs::create_directories(directory);
    auto written = [&](char const* text)
    {
        std::ofstream{directory / "value"} << text << '\n';
        return directory / "value";
    };
    EXPECT_EQ(hex_attribute(written("8086")), 0x8086);
    EXPECT_EQ(decimal_attribute(written("12 ")), 12);
    EXPECT_EQ(hex_attribute(written("80zz")), -1);
    EXPECT_EQ(decimal_attribute(written("4x")), -1);
    EXPECT_EQ(decimal_attribute(written("")), -1);
    EXPECT_EQ(decimal_attribute(directory / "missing"), -1);
    fs::remove_all(directory);
}

TEST(SysfsAttribute, FindsTheDirectoryOfACharacterDevice)
{
    auto null = char_device("/dev/null");
    ASSERT_TRUE(null);
    EXPECT_EQ(*null, fs::path{"/sys/dev/char/1:3"});
    EXPECT_EQ(char_device("/dev/kickcam-missing").error(), Errc::device_lost);
    EXPECT_EQ(char_device("/dev").error(), Errc::not_available);
}
