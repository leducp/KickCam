#include <gtest/gtest.h>

#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <string_view>

#include "uvc/v4l2/Sysfs.h"

using namespace kickcam;
using namespace kickcam::uvc::v4l2;
namespace fs = std::filesystem;

namespace
{
    // A USB device with video interfaces, and node directories whose device link leads to an interface.
    class Sysfs : public testing::Test
    {
    protected:
        void SetUp() override
        {
            root = fs::path{testing::TempDir()} / ("kickcam-sysfs-" + std::string{testing::UnitTest::GetInstance()->current_test_info()->name()});
            fs::remove_all(root);
            fs::create_directories(root / "usb");
        }

        void TearDown() override
        {
            fs::remove_all(root);
        }

        static void write(fs::path const& path, std::string_view text)
        {
            std::ofstream{path} << text << '\n';
        }

        void interface(std::string const& name, int number, int subclass, std::string_view label)
        {
            fs::path const path = root / "usb" / name;
            fs::create_directories(path);
            write(path / "bInterfaceNumber", std::format("{:02x}", number));
            write(path / "bInterfaceClass", "0e");
            write(path / "bInterfaceSubClass", std::format("{:02}", subclass));
            write(path / "interface", label);
        }

        fs::path node(std::string const& name, std::string const& interface_name)
        {
            fs::create_directories(root / name);
            fs::create_directory_symlink(fs::path{".."} / "usb" / interface_name, root / name / "device");
            return root / name;
        }

        fs::path root;
    };
}

TEST_F(Sysfs, UsbInfoTrimsPaddedStrings)
{
    write(root / "usb" / "manufacturer", "Intel(R) RealSense(TM) Depth Camera 455 ");
    write(root / "usb" / "product", "Intel(R) RealSense(TM) Depth Camera 455 ");
    write(root / "usb" / "serial", "243323062081");
    write(root / "usb" / "bcdDevice", "5110");
    interface("2-2:1.0", 0, 1, "");
    DeviceInfo const info = usb_info(node("video8", "2-2:1.0"));
    EXPECT_EQ(info.vendor, "Intel(R) RealSense(TM) Depth Camera 455");
    EXPECT_EQ(info.model, "Intel(R) RealSense(TM) Depth Camera 455");
    EXPECT_EQ(info.serial, "243323062081");
    EXPECT_EQ(info.version, "5110");
    EXPECT_EQ(info.user_name, "");
}

TEST_F(Sysfs, UsbInfoIsEmptyOffUsb)
{
    interface("platform", 0, 1, "");
    DeviceInfo const info = usb_info(node("video0", "platform"));
    EXPECT_EQ(info.vendor, "");
    EXPECT_EQ(info.model, "");
}

TEST_F(Sysfs, SourcesAreTheStreamingInterfacesOfTheFunction)
{
    write(root / "usb" / "product", "Intel(R) RealSense(TM) Depth Camera 455 ");
    std::string const prefix = "Intel(R) RealSense(TM) Depth Camera 455  ";
    interface("2-2:1.0", 0, 1, prefix + "Depth");
    interface("2-2:1.1", 1, 2, prefix + "Depth");
    interface("2-2:1.2", 2, 2, prefix + "Y");
    interface("2-2:1.3", 3, 1, prefix + "RGB");
    interface("2-2:1.4", 4, 2, prefix + "RGB");
    fs::path const depth = node("video8", "2-2:1.0");
    fs::path const colour = node("video12", "2-2:1.3");
    EXPECT_EQ(source_of(depth, 0), "Depth");
    EXPECT_EQ(source_of(depth, 1), "Y");
    EXPECT_EQ(source_of(colour, 0), "RGB");
}

TEST_F(Sysfs, UnnamedStreamTakesTheFunctionName)
{
    write(root / "usb" / "product", "Integrated Camera");
    interface("1-1:1.0", 0, 1, "Integrated Camera");
    interface("1-1:1.1", 1, 2, "");
    interface("1-1:1.2", 2, 1, "Integrated IR Camera");
    interface("1-1:1.3", 3, 2, "");
    EXPECT_EQ(source_of(node("video0", "1-1:1.0"), 0), "Integrated Camera");
    EXPECT_EQ(source_of(node("video2", "1-1:1.2"), 0), "Integrated IR Camera");
}

TEST_F(Sysfs, NoNameIsEmpty)
{
    interface("3-1:1.0", 0, 1, "");
    interface("3-1:1.1", 1, 2, "");
    EXPECT_EQ(source_of(node("video4", "3-1:1.0"), 0), "");
    EXPECT_EQ(source_of(root / "missing", 0), "");
}
