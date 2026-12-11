#include <gtest/gtest.h>

#include <vector>

#include "kickcam/Parameters.h"
#include "common/helpers.h"
#include "genapi/helpers.h"

using namespace kickcam;
using namespace kickcam::genapi;

namespace
{
    // OffsetX can only grow once Width shrinks: its maximum is 64 - Width.
    constexpr char const* CAMERA = R"(
        <Category Name="Root"><pFeature>ImageFormatControl</pFeature><pFeature>DeviceControl</pFeature><pFeature>TransportLayerControl</pFeature></Category>
        <Category Name="ImageFormatControl">
            <pFeature>OffsetX</pFeature><pFeature>Width</pFeature><pFeature>SensorWidth</pFeature><pFeature>Reverse</pFeature>
            <pFeature>Mode</pFeature><pFeature>Start</pFeature><pFeature>Lut</pFeature>
        </Category>
        <Category Name="DeviceControl"><pFeature>DeviceUserID</pFeature><pFeature>UserSetDefault</pFeature></Category>
        <Category Name="TransportLayerControl"><pFeature>GevSCPSPacketSize</pFeature><pFeature>TLParamsLocked</pFeature></Category>
        <Integer Name="Width"><pValue>WidthReg</pValue><Min>8</Min><Max>64</Max></Integer>
        <IntReg Name="WidthReg"><Address>0</Address><Length>1</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>
        <Integer Name="OffsetX"><pValue>OffsetReg</pValue><Min>0</Min><pMax>OffsetMax</pMax></Integer>
        <IntReg Name="OffsetReg"><Address>1</Address><Length>1</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>
        <IntSwissKnife Name="OffsetMax"><pVariable Name="W">Width</pVariable><Formula>64 - W</Formula></IntSwissKnife>
        <Integer Name="SensorWidth"><Value>64</Value><ImposedAccessMode>RO</ImposedAccessMode></Integer>
        <Boolean Name="Reverse"><pValue>ReverseReg</pValue></Boolean>
        <IntReg Name="ReverseReg"><Address>2</Address><Length>1</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>
        <Enumeration Name="Mode"><EnumEntry Name="Slow"><Value>1</Value></EnumEntry><EnumEntry Name="Fast"><Value>2</Value></EnumEntry><pValue>ModeReg</pValue></Enumeration>
        <IntReg Name="ModeReg"><Address>3</Address><Length>1</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>
        <Command Name="Start"><pValue>StartReg</pValue><CommandValue>1</CommandValue></Command>
        <IntReg Name="StartReg"><Address>4</Address><Length>1</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>
        <Register Name="Lut"><Address>8</Address><Length>4</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></Register>
        <StringReg Name="DeviceUserID"><Address>16</Address><Length>8</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></StringReg>
        <Integer Name="UserSetDefault"><pValue>UserSetReg</pValue></Integer>
        <IntReg Name="UserSetReg"><Address>5</Address><Length>1</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>
        <Integer Name="GevSCPSPacketSize"><pValue>PacketReg</pValue></Integer>
        <IntReg Name="PacketReg"><Address>6</Address><Length>1</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>
        <Integer Name="TLParamsLocked"><pValue>LockReg</pValue></Integer>
        <IntReg Name="LockReg"><Address>7</Address><Length>1</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>)";

    class Parameters : public NodeMapTest
    {
    protected:
        void SetUp() override
        {
            ASSERT_TRUE(parse(CAMERA));
            port.store(0, {64, 0, 1, 2});
        }
    };
}

TEST_F(Parameters, ReadsTheImageParametersInCategoryOrder)
{
    EXPECT_EQ(read_parameters(*map), (std::vector<Setting>{{"OffsetX", "0"}, {"Width", "64"}, {"Reverse", "true"}, {"Mode", "Fast"}}));
}

TEST_F(Parameters, WritesInPassesUntilEveryDependencyIsMet)
{
    // In file order, OffsetX 16 is above its maximum until Width drops to 48.
    std::vector<Setting> const saved{{"OffsetX", "16"}, {"Width", "48"}, {"Reverse", "false"}, {"Mode", "Slow"}};
    EXPECT_TRUE(write_parameters(*map, saved).empty());
    EXPECT_EQ(read_parameters(*map), saved);

    std::vector<Error> const errors = write_parameters(*map, std::vector<Setting>{{"Width", "56"}, {"Mode", "Medium"}, {"Missing", "1"}});
    ASSERT_EQ(errors.size(), 2u);
    EXPECT_TRUE(errors[0].detail.starts_with("Mode=Medium: ")) << errors[0].detail;
    EXPECT_EQ(errors[1], Errc::not_available);
    EXPECT_EQ(*map->get<Integer>("Width")->get(), 56) << "a failure leaves the other settings written";
}

TEST(ParameterFile, FormatsAndParsesSettingLines)
{
    std::vector<Setting> const settings{{"Width", "640"}, {"Name", "left=wrist"}, {"Empty", ""}};
    std::string const text = format_settings(settings);
    EXPECT_EQ(text, "Width=640\nName=left=wrist\nEmpty=\n");
    EXPECT_EQ(parse_settings(text), settings);
    EXPECT_EQ(parse_settings("# saved\r\n\r\nWidth=640\r\nName=left=wrist\nEmpty="), settings);
    auto wrong = parse_settings("Width=640\n=8\n");
    ASSERT_FALSE(wrong);
    EXPECT_EQ(wrong.error(), Errc::invalid_value);
    EXPECT_EQ(wrong.error().detail, "line 2: =8: expected FEATURE=VALUE");
    EXPECT_EQ(error_of(setting_of("Width")), Errc::invalid_value);
}
