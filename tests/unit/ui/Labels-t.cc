#include <gtest/gtest.h>

#include <cstdint>
#include <limits>

#include "Labels.h"

using namespace kickcam::ui;

TEST(Labels, spaces_entry_names)
{
    EXPECT_EQ(spaced("BayerRG12Packed"), "Bayer RG 12 Packed");
    EXPECT_EQ(spaced("BayerGB8"), "Bayer GB 8");
    EXPECT_EQ(spaced("RGB8"), "RGB 8");
    EXPECT_EQ(spaced("Mono8"), "Mono 8");
    EXPECT_EQ(spaced("Continuous"), "Continuous");
}

TEST(Labels, transport_of_names_the_spec_transport)
{
    EXPECT_EQ(transport_of("gev:192.168.88.5%eth0"), "GigE Vision");
    EXPECT_EQ(transport_of("u3v:/dev/bus/usb/002/005"), "USB3 Vision");
    EXPECT_EQ(transport_of("playerone:4-2"), "Player One");
    EXPECT_EQ(transport_of("virtual:x"), "virtual");
}

TEST(Labels, source_of_drops_the_model_uvc_repeats)
{
    kickcam::Discovered camera;
    camera.info.model = "Integrated Camera";
    camera.source = "Integrated Camera - Integrated IR Camera";
    EXPECT_EQ(source_of(camera), "Integrated IR Camera");
    camera.source = "Integrated Camera";
    EXPECT_EQ(source_of(camera), "");
    camera.source = "Depth";
    EXPECT_EQ(source_of(camera), "Depth");
}

TEST(Labels, parameter_file_names_the_source_and_stays_in_the_directory)
{
    kickcam::Discovered camera;
    camera.info.model = "D435";
    camera.info.serial = "8123";
    EXPECT_EQ(parameter_file(camera), "8123.txt");
    camera.source = "Depth";
    EXPECT_EQ(parameter_file(camera), "8123-Depth.txt");
    camera.source = "Color";
    EXPECT_EQ(parameter_file(camera), "8123-Color.txt");

    camera.source.clear();
    camera.info.serial.clear();
    EXPECT_EQ(parameter_file(camera), "D435.txt");
    camera.info.serial = "../etc/passwd";
    EXPECT_EQ(parameter_file(camera), "_etc_passwd.txt");
    camera.info.serial = "/abs/path";
    EXPECT_EQ(parameter_file(camera), "_abs_path.txt");
    camera.info.serial = "a\\b";
    EXPECT_EQ(parameter_file(camera), "a_b.txt");
    camera.info.model.clear();
    camera.info.serial.clear();
    EXPECT_EQ(parameter_file(camera), "camera.txt");
    camera.info.serial = "..";
    EXPECT_EQ(parameter_file(camera), "camera.txt");
}

TEST(Labels, real_of_reads_whole_decimal_numbers)
{
    EXPECT_EQ(real_of("1.5"), 1.5);
    EXPECT_EQ(real_of("-2"), -2.0);
    EXPECT_EQ(real_of("1e-3"), 1e-3);
    for (std::string_view wrong : {"", "1.5x", "abc", "1,5"})
    {
        EXPECT_EQ(real_of(wrong).error(), kickcam::Errc::invalid_value) << wrong;
    }
}

TEST(Labels, range_text_drops_the_limits_the_camera_does_not_give)
{
    constexpr int64_t LOW = std::numeric_limits<int64_t>::min();
    constexpr int64_t HIGH = std::numeric_limits<int64_t>::max();
    EXPECT_EQ(range_text(int64_t{16}, int64_t{4096}, 4, "px"), "16 to 4096, step 4 px");
    EXPECT_EQ(range_text(int64_t{0}, int64_t{63}, 1, ""), "0 to 63");
    EXPECT_EQ(range_text(LOW, HIGH, 1, "px"), "");
    EXPECT_EQ(range_text(int64_t{0}, HIGH, 1, ""), "from 0");
    EXPECT_EQ(range_text(LOW, int64_t{5}, 1, ""), "up to 5");
}

TEST(Labels, range_text_writes_reals_without_an_exponent)
{
    constexpr double HIGH = std::numeric_limits<double>::max();
    EXPECT_EQ(range_text(10.0, 1000000.0, "us"), "10 to 1000000 us");
    EXPECT_EQ(range_text(0.05, 4.0, ""), "0.05 to 4");
    EXPECT_EQ(range_text(-1.5, 23.98126, "dB"), "-1.5 to 23.9813 dB");
    EXPECT_EQ(range_text(0.0, HIGH, ""), "from 0");
    EXPECT_EQ(range_text(-HIGH, HIGH, "dB"), "");
    EXPECT_EQ(range_text(0.0, 1e-6, "s"), "0 to 1e-06 s");
}
