#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <string>

#include "kickcam/Control.h"
#include "kickcam/processing/Statistics.h"
#include "genapi/helpers.h"

using namespace kickcam;
using namespace kickcam::genapi;

namespace
{
    constexpr processing::Step EXPOSURE{.rate = 1.0, .max_factor = 4.0, .tolerance = 0.05};
    constexpr processing::Step BALANCE{.rate = 0.5, .max_factor = 1.25, .tolerance = 0.02};

    constexpr char const* EXPOSURE_TIME = R"(
        <Float Name="ExposureTime"><pValue>ExposureReg</pValue><Min>10</Min><Max>100000</Max></Float>
        <FloatReg Name="ExposureReg"><Address>0x40</Address><Length>8</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></FloatReg>)";

    // SFNC: one ratio register per colour, at 0x10 + 4 x the selector.
    constexpr char const* RATIOS = R"(
        <Enumeration Name="BalanceRatioSelector">
            <EnumEntry Name="Red"><Value>0</Value></EnumEntry>
            <EnumEntry Name="Green"><Value>1</Value></EnumEntry>
            <EnumEntry Name="Blue"><Value>2</Value></EnumEntry>
            <pValue>SelectorReg</pValue>
        </Enumeration>
        <IntReg Name="SelectorReg"><Address>0</Address><Length>4</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>
        <Float Name="BalanceRatio"><pValue>RatioReg</pValue><Min>0.25</Min><Max>4</Max></Float>
        <FloatReg Name="RatioReg"><Address>0x10</Address><pIndex Offset="4">BalanceRatioSelector</pIndex><Length>4</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></FloatReg>)";

    constexpr char const* VENDOR_GAINS = R"(
        <IntReg Name="RGain"><Address>0x20</Address><Length>1</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>
        <IntReg Name="BGain"><Address>0x22</Address><Length>1</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>)";

    // grey_world's gains for a grey scene seen through the camera's red and blue gains.
    std::array<float, 3> correction(double red, double blue)
    {
        processing::Statistics statistics;
        statistics.range = 1000;
        statistics.sums[0] = {static_cast<uint64_t>(std::lround(10000.0 * red)), 10000,
                              static_cast<uint64_t>(std::lround(10000.0 * blue))};
        statistics.cells[0] = 1;
        return *processing::grey_world(statistics);
    }
}

class Control : public NodeMapTest
{
};

TEST_F(Control, step_feature_scales_a_float_within_its_range)
{
    ASSERT_TRUE(parse(EXPOSURE_TIME));
    Float& exposure = *map->get<Float>("ExposureTime");
    ASSERT_TRUE(exposure.set(1000.0));

    EXPECT_EQ(step_feature(*map, "ExposureTime", 2.0, EXPOSURE), true);
    EXPECT_DOUBLE_EQ(*exposure.get(), 2000.0);
    EXPECT_EQ(step_feature(*map, "ExposureTime", 100.0, EXPOSURE), true);
    EXPECT_DOUBLE_EQ(*exposure.get(), 8000.0);
    EXPECT_EQ(step_feature(*map, "ExposureTime", 100.0, EXPOSURE), true);
    EXPECT_EQ(step_feature(*map, "ExposureTime", 100.0, EXPOSURE), true);
    EXPECT_DOUBLE_EQ(*exposure.get(), 100000.0);
    EXPECT_EQ(step_feature(*map, "ExposureTime", 100.0, EXPOSURE), false);

    int const reads = port.reads;
    int const writes = port.writes;
    EXPECT_EQ(step_feature(*map, "ExposureTime", 1.01, EXPOSURE), false);
    EXPECT_EQ(port.reads, reads);
    EXPECT_EQ(port.writes, writes);
}

TEST_F(Control, step_feature_rounds_an_integer)
{
    ASSERT_TRUE(parse(VENDOR_GAINS));
    port.store(0x20, {100});
    EXPECT_EQ(step_feature(*map, "RGain", 1.004, processing::Step{.tolerance = 0.0}), false);
    EXPECT_EQ(port.load(0x20, 1), std::vector<uint8_t>{100});
    EXPECT_EQ(step_feature(*map, "RGain", 1.25, EXPOSURE), true);
    EXPECT_EQ(port.load(0x20, 1), std::vector<uint8_t>{125});
    EXPECT_EQ(step_feature(*map, "RGain", 4.0, EXPOSURE), true);
    EXPECT_EQ(port.load(0x20, 1), std::vector<uint8_t>{255});
}

TEST_F(Control, step_feature_fails_as_the_feature)
{
    ASSERT_TRUE(parse(R"(<IntReg Name="Gain"><Address>0</Address><Length>1</Length><AccessMode>RO</AccessMode><pPort>Device</pPort></IntReg>)"));
    port.store(0, {10});
    EXPECT_EQ(error_of(step_feature(*map, "ExposureTime", 2.0, EXPOSURE)), Errc::not_available);
    EXPECT_EQ(error_of(step_feature(*map, "Gain", 2.0, EXPOSURE)), Errc::not_writable);
    port.failure = make_error_code(Errc::timeout);
    EXPECT_EQ(error_of(step_feature(*map, "Gain", 2.0, EXPOSURE)), Errc::timeout);
}

TEST_F(Control, balance_ratios_go_through_the_selector)
{
    ASSERT_TRUE(parse(RATIOS));
    for (Colour colour : COLOURS)
    {
        ASSERT_TRUE(write_balance(*map, colour, 1.0 + 0.5 * static_cast<double>(channel(colour))));
    }
    for (Colour colour : COLOURS)
    {
        auto gain = read_balance(*map, colour);
        ASSERT_TRUE(gain);
        EXPECT_DOUBLE_EQ(gain->value, 1.0 + 0.5 * static_cast<double>(channel(colour)));
        EXPECT_DOUBLE_EQ(gain->min, 0.25);
        EXPECT_DOUBLE_EQ(gain->max, 4.0);
        EXPECT_TRUE(gain->writable);
    }
    EXPECT_EQ(map->get<Enumeration>("BalanceRatioSelector")->get(), "Blue");
    EXPECT_EQ(port.load(0x18, 4), (std::vector<uint8_t>{0x00, 0x00, 0x00, 0x40}));
}

TEST_F(Control, balance_falls_back_to_vendor_gains)
{
    ASSERT_TRUE(parse(VENDOR_GAINS));
    port.store(0x20, {40});
    ASSERT_TRUE(write_balance(*map, Colour::blue, 63.6));
    EXPECT_EQ(port.load(0x22, 1), std::vector<uint8_t>{64});
    auto red = read_balance(*map, Colour::red);
    ASSERT_TRUE(red);
    EXPECT_DOUBLE_EQ(red->value, 40.0);
    EXPECT_DOUBLE_EQ(red->max, 255.0);
    EXPECT_EQ(error_of(read_balance(*map, Colour::green)), Errc::not_available);
}

TEST_F(Control, white_balance_converges_on_the_camera_ratios)
{
    // The scene is red-heavy and blue-poor: grey once red is divided by 1.8 and blue multiplied by 1.5.
    ASSERT_TRUE(parse(RATIOS));
    for (Colour colour : COLOURS)
    {
        ASSERT_TRUE(write_balance(*map, colour, 1.0));
    }
    for (int i = 0; i < 10; ++i)
    {
        double const red = 1.8 * read_balance(*map, Colour::red)->value;
        double const blue = read_balance(*map, Colour::blue)->value / 1.5;
        ASSERT_TRUE(step_white_balance(*map, correction(red, blue), BALANCE));
    }
    EXPECT_NEAR(read_balance(*map, Colour::red)->value, 1.0 / 1.8, 0.02);
    EXPECT_DOUBLE_EQ(read_balance(*map, Colour::green)->value, 1.0);
    EXPECT_NEAR(read_balance(*map, Colour::blue)->value, 1.5, 0.04);

    int const reads = port.reads;
    int const writes = port.writes;
    EXPECT_EQ(step_white_balance(*map, {1.0f, 1.0f, 1.0f}, BALANCE), false);
    EXPECT_EQ(port.reads, reads);
    EXPECT_EQ(port.writes, writes);
}

TEST_F(Control, white_balance_steps_vendor_gains)
{
    ASSERT_TRUE(parse(VENDOR_GAINS));
    port.store(0x20, {100});
    port.store(0x22, {100});
    EXPECT_EQ(step_white_balance(*map, {0.5f, 1.0f, 1.21f}, BALANCE), true);
    EXPECT_EQ(port.load(0x20, 1), std::vector<uint8_t>{80});
    EXPECT_EQ(port.load(0x22, 1), std::vector<uint8_t>{110});
}
