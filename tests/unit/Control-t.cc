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

    constexpr char const* EXPOSURE_TIME = R"(
        <Float Name="ExposureTime"><pValue>ExposureReg</pValue><Min>10</Min><Max>100000</Max></Float>
        <FloatReg Name="ExposureReg"><Address>0x40</Address><Length>8</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></FloatReg>)";

    constexpr char const* GAIN = R"(
        <Float Name="Gain"><pValue>GainReg</pValue><Min>0</Min><Max>24</Max></Float>
        <FloatReg Name="GainReg"><Address>0x50</Address><Length>8</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></FloatReg>)";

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

TEST_F(Control, step_feature_snaps_an_integer_to_its_increment)
{
    ASSERT_TRUE(parse(R"(<Integer Name="Gain"><pValue>GainReg</pValue><Min>1</Min><Max>255</Max><Inc>4</Inc></Integer>
        <IntReg Name="GainReg"><Address>0</Address><Length>1</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>)"));
    port.store(0, {9});
    EXPECT_EQ(step_feature(*map, "Gain", 1.5, EXPOSURE), true);
    EXPECT_EQ(port.load(0, 1), std::vector<uint8_t>{13});
    EXPECT_EQ(step_feature(*map, "Gain", 4.0, EXPOSURE), true);
    EXPECT_EQ(port.load(0, 1), std::vector<uint8_t>{53});

    int const writes = port.writes;
    EXPECT_EQ(step_feature(*map, "Gain", 1.01, processing::Step{.tolerance = 0.0}), false);
    EXPECT_EQ(port.writes, writes);

    port.store(0, {201});
    EXPECT_EQ(step_feature(*map, "Gain", 4.0, EXPOSURE), true);
    EXPECT_EQ(port.load(0, 1), std::vector<uint8_t>{253});
    EXPECT_EQ(step_feature(*map, "Gain", 4.0, EXPOSURE), false);
}

TEST_F(Control, step_feature_snaps_a_float_to_its_increment)
{
    ASSERT_TRUE(parse(R"(<Float Name="ExposureTime"><pValue>ExposureReg</pValue><Min>10</Min><Max>100000</Max><Inc>4</Inc></Float>
        <FloatReg Name="ExposureReg"><Address>0x40</Address><Length>8</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></FloatReg>)"));
    Float& exposure = *map->get<Float>("ExposureTime");
    ASSERT_TRUE(exposure.set(1000.0));
    EXPECT_EQ(step_feature(*map, "ExposureTime", 1.2345, EXPOSURE), true);
    EXPECT_DOUBLE_EQ(*exposure.get(), 1234.0);

    ASSERT_TRUE(exposure.set(50000.0));
    EXPECT_EQ(step_feature(*map, "ExposureTime", 4.0, EXPOSURE), true);
    EXPECT_DOUBLE_EQ(*exposure.get(), 99998.0);
}

TEST_F(Control, step_feature_rejects_inverted_limits)
{
    ASSERT_TRUE(parse(R"(<Integer Name="Gain"><pValue>GainReg</pValue><Min>10</Min><Max>5</Max></Integer>
        <IntReg Name="GainReg"><Address>0</Address><Length>1</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>)"));
    port.store(0, {7});
    EXPECT_EQ(error_of(step_feature(*map, "Gain", 2.0, EXPOSURE)), Errc::out_of_range);
    EXPECT_EQ(port.writes, 0);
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
    ASSERT_TRUE(parse(RATIOS));
    for (Colour colour : COLOURS)
    {
        ASSERT_TRUE(write_balance(*map, colour, 1.0));
    }
    processing::AutoWhiteBalance balance;
    for (int i = 0; i < 10; ++i)
    {
        double const red = 1.8 * read_balance(*map, Colour::red)->value;
        double const blue = read_balance(*map, Colour::blue)->value / 1.5;
        ASSERT_TRUE(step_white_balance(*map, balance, correction(red, blue)));
    }
    EXPECT_NEAR(read_balance(*map, Colour::red)->value, 1.0 / 1.8, 0.02);
    EXPECT_DOUBLE_EQ(read_balance(*map, Colour::green)->value, 1.0);
    EXPECT_NEAR(read_balance(*map, Colour::blue)->value, 1.5, 0.04);

    int const reads = port.reads;
    int const writes = port.writes;
    EXPECT_EQ(step_white_balance(*map, balance, {1.0f, 1.0f, 1.0f}), false);
    EXPECT_EQ(port.reads, reads);
    EXPECT_EQ(port.writes, writes);
}

TEST_F(Control, white_balance_steps_vendor_gains)
{
    ASSERT_TRUE(parse(VENDOR_GAINS));
    port.store(0x20, {100});
    port.store(0x22, {100});
    processing::AutoWhiteBalance balance;
    balance.settling.frames = 1;
    EXPECT_EQ(step_white_balance(*map, balance, {0.5f, 1.0f, 1.21f}), true);
    EXPECT_FALSE(balance.settling.measure_frame());
    EXPECT_TRUE(balance.settling.measure_frame());
    EXPECT_EQ(port.load(0x20, 1), std::vector<uint8_t>{80});
    EXPECT_EQ(port.load(0x22, 1), std::vector<uint8_t>{110});
}

TEST_F(Control, step_exposure_moves_the_time_then_the_gain)
{
    ASSERT_TRUE(parse(std::string{EXPOSURE_TIME} + GAIN));
    Float& time = *map->get<Float>("ExposureTime");
    Float& gain = *map->get<Float>("Gain");
    ASSERT_TRUE(time.set(1000.0));
    ASSERT_TRUE(gain.set(0.0));
    processing::AutoExposure automatic;
    automatic.settling.frames = 0;
    processing::Exposure const ceiling{4000.0, 12.0};

    EXPECT_EQ(step_exposure(*map, automatic, automatic.target / 8.0, ceiling), true);
    EXPECT_DOUBLE_EQ(*time.get(), 4000.0);
    EXPECT_DOUBLE_EQ(*gain.get(), 0.0);
    EXPECT_EQ(step_exposure(*map, automatic, automatic.target / 2.0, ceiling), true);
    EXPECT_DOUBLE_EQ(*time.get(), 4000.0);
    EXPECT_GT(*gain.get(), 0.0);
    int const reads = port.reads;
    EXPECT_EQ(step_exposure(*map, automatic, 1.01 * automatic.target, ceiling), false);
    EXPECT_EQ(port.reads, reads);

    ASSERT_TRUE(gain.set(1.0));
    automatic.damping = {}; // undamped: a reversal halves the next step
    EXPECT_EQ(step_exposure(*map, automatic, 2.0 * automatic.target, ceiling), true);
    EXPECT_DOUBLE_EQ(*time.get(), 4000.0);
    EXPECT_DOUBLE_EQ(*gain.get(), 0.0);
    EXPECT_EQ(step_exposure(*map, automatic, 2.0 * automatic.target, ceiling), true);
    EXPECT_DOUBLE_EQ(*time.get(), 2000.0);
}

TEST_F(Control, step_exposure_without_gain_moves_the_time_alone)
{
    ASSERT_TRUE(parse(EXPOSURE_TIME));
    Float& time = *map->get<Float>("ExposureTime");
    ASSERT_TRUE(time.set(100000.0));
    processing::AutoExposure automatic;
    automatic.settling.frames = 0;
    processing::Exposure const unbounded{1e9, 1e9};
    EXPECT_EQ(step_exposure(*map, automatic, automatic.target / 2.0, unbounded), false);
    automatic.damping = {};
    EXPECT_EQ(step_exposure(*map, automatic, 2.0 * automatic.target, unbounded), true);
    EXPECT_DOUBLE_EQ(*time.get(), 50000.0);
}

TEST_F(Control, step_exposure_stays_at_or_below_the_ceiling_on_the_increments)
{
    ASSERT_TRUE(parse(R"(<Integer Name="ExposureTime"><pValue>ExposureReg</pValue><Min>0</Min><Max>100</Max><Inc>10</Inc></Integer>
        <IntReg Name="ExposureReg"><Address>0x40</Address><Length>4</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>
        <Integer Name="Gain"><pValue>GainReg</pValue><Min>0</Min><Max>24</Max></Integer>
        <IntReg Name="GainReg"><Address>0x50</Address><Length>4</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>)"));
    Integer& time = *map->get<Integer>("ExposureTime");
    Integer& gain = *map->get<Integer>("Gain");
    ASSERT_TRUE(time.set(10));
    ASSERT_TRUE(gain.set(1));
    processing::AutoExposure automatic;
    automatic.settling.frames = 0;
    processing::Exposure const ceiling{36.0, 2.5};

    EXPECT_EQ(step_exposure(*map, automatic, automatic.target / 8.0, ceiling), true);
    EXPECT_EQ(*time.get(), 30);
    EXPECT_EQ(step_exposure(*map, automatic, automatic.target / 8.0, ceiling), true);
    EXPECT_EQ(*time.get(), 30);
    EXPECT_EQ(*gain.get(), 2);
}

TEST_F(Control, step_exposure_raises_a_zero_gain_and_settles_only_on_a_write)
{
    ASSERT_TRUE(parse(std::string{EXPOSURE_TIME} + R"(<Integer Name="Gain"><pValue>GainReg</pValue><Min>0</Min><Max>24</Max></Integer>
        <IntReg Name="GainReg"><Address>0x50</Address><Length>4</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>)"));
    ASSERT_TRUE(map->get<Float>("ExposureTime")->set(100000.0));
    Integer& gain = *map->get<Integer>("Gain");
    ASSERT_TRUE(gain.set(0));
    processing::AutoExposure automatic;
    automatic.settling.frames = 1;
    processing::Exposure const unbounded{1e9, 1e9};

    EXPECT_EQ(step_exposure(*map, automatic, automatic.target / 4.0, unbounded), true);
    EXPECT_EQ(*gain.get(), 1);
    EXPECT_FALSE(automatic.settling.measure_frame());
    EXPECT_TRUE(automatic.settling.measure_frame());

    ASSERT_TRUE(gain.set(5));
    EXPECT_EQ(step_exposure(*map, automatic, automatic.target / 1.06, unbounded), false);
    EXPECT_EQ(*gain.get(), 5);
    EXPECT_TRUE(automatic.settling.measure_frame());
}

TEST_F(Control, step_exposure_converges_on_a_gain_in_db)
{
    struct Case
    {
        double min;
        double max;
        double gain;
        double needed; // gain at the full time that gives the target
        double time;   // ExposureTime that gives the target
    };
    for (Case const& c : {Case{0.0, 48.0, 12.0, 24.0, 100000.0}, Case{-6.0, 24.0, 0.0, -18.0, 25119.0}})
    {
        ASSERT_TRUE(parse(std::string{EXPOSURE_TIME} + "<Float Name=\"Gain\"><pValue>GainReg</pValue><Min>"
                          + std::to_string(c.min) + "</Min><Max>" + std::to_string(c.max) + R"(</Max><Unit>dB</Unit></Float>
            <FloatReg Name="GainReg"><Address>0x50</Address><Length>8</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></FloatReg>)"));
        Float& time = *map->get<Float>("ExposureTime");
        Float& gain = *map->get<Float>("Gain");
        ASSERT_TRUE(time.set(100000.0));
        ASSERT_TRUE(gain.set(c.gain));
        processing::AutoExposure automatic;
        automatic.settling.frames = 0;
        auto level = [&]
        {
            return automatic.target * (*time.get() / 100000.0) * std::pow(10.0, (*gain.get() - c.needed) / 20.0);
        };
        for (int i = 0; i < 20; ++i)
        {
            ASSERT_TRUE(step_exposure(*map, automatic, level(), {1e9, 1e9}));
        }
        EXPECT_NEAR(level(), automatic.target, automatic.step.tolerance * automatic.target) << c.max;
        EXPECT_NEAR(*time.get(), c.time, 0.05 * c.time) << c.max;
        EXPECT_GE(*gain.get(), c.min) << c.max;
    }
}

// The GE134GC declares Gain from 1 but keeps 2.5 for any write below it.
TEST_F(Control, step_exposure_moves_the_time_when_the_gain_ignores_a_write)
{
    ASSERT_TRUE(parse(std::string{EXPOSURE_TIME} + R"(<Float Name="Gain"><pValue>GainFloor</pValue><Min>1</Min><Max>16</Max></Float>
        <Converter Name="GainFloor"><FormulaTo>FROM &lt; 2.5 ? 2.5 : FROM</FormulaTo><FormulaFrom>TO</FormulaFrom><pValue>GainReg</pValue></Converter>
        <FloatReg Name="GainReg"><Address>0x50</Address><Length>8</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></FloatReg>)"));
    Float& time = *map->get<Float>("ExposureTime");
    Float& gain = *map->get<Float>("Gain");
    ASSERT_TRUE(time.set(100000.0));
    ASSERT_TRUE(gain.set(2.5));
    processing::AutoExposure automatic;
    automatic.settling.frames = 0;

    EXPECT_EQ(step_exposure(*map, automatic, 2.0 * automatic.target, {1e9, 1e9}), true);
    EXPECT_DOUBLE_EQ(*gain.get(), 2.5);
    EXPECT_DOUBLE_EQ(*time.get(), 50000.0);
}

// The GE134GC with Gamma 201: the measured level follows the exposure squared.
TEST_F(Control, step_exposure_settles_on_a_squared_response)
{
    ASSERT_TRUE(parse(EXPOSURE_TIME));
    Float& time = *map->get<Float>("ExposureTime");
    ASSERT_TRUE(time.set(1000.0));
    processing::AutoExposure automatic;
    automatic.settling.frames = 0;
    auto level = [&] { return automatic.target * std::pow(*time.get() / 7000.0, 2.0); };
    for (int i = 0; i < 20; ++i)
    {
        ASSERT_TRUE(step_exposure(*map, automatic, level(), {1e9, 1e9}));
    }
    EXPECT_NEAR(*time.get(), 7000.0, 0.03 * 7000.0);
    EXPECT_EQ(step_exposure(*map, automatic, level(), {1e9, 1e9}), false);
}

TEST_F(Control, step_exposure_fails_as_the_feature)
{
    ASSERT_TRUE(parse(GAIN));
    processing::AutoExposure automatic;
    EXPECT_EQ(error_of(step_exposure(*map, automatic, 0.1, {1e9, 1e9})), Errc::not_available);
    ASSERT_TRUE(parse(std::string{EXPOSURE_TIME} + GAIN));
    port.failure = make_error_code(Errc::timeout);
    EXPECT_EQ(error_of(step_exposure(*map, automatic, 0.1, {1e9, 1e9})), Errc::timeout);
}
