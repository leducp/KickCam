#include <gtest/gtest.h>

#include "helpers.h"

using namespace kickcam;
using namespace kickcam::genapi;

class SetFromText : public NodeMapTest
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(parse(R"(<Integer Name="Width"><pValue>WidthReg</pValue><Min>16</Min><Max>64</Max></Integer>
             <IntReg Name="WidthReg"><Address>0</Address><Length>1</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>
             <Float Name="Exposure"><Value>100.5</Value><Min>10</Min><Max>1000</Max></Float>
             <Boolean Name="Reverse"><pValue>ReverseReg</pValue><OnValue>3</OnValue><OffValue>1</OffValue></Boolean>
             <IntReg Name="ReverseReg"><Address>1</Address><Length>1</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>
             <Enumeration Name="Mode"><EnumEntry Name="Slow"><Value>1</Value></EnumEntry><EnumEntry Name="Fast"><Value>7</Value></EnumEntry><pValue>ModeReg</pValue></Enumeration>
             <IntReg Name="ModeReg"><Address>2</Address><Length>1</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>
             <StringReg Name="UserName"><Address>8</Address><Length>8</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></StringReg>
             <Command Name="Start"><pValue>StartReg</pValue><CommandValue>1</CommandValue></Command>
             <IntReg Name="StartReg"><Address>3</Address><Length>1</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>)"));
    }
};

TEST_F(SetFromText, WritesEachKindOfFeature)
{
    EXPECT_TRUE(set_from_text(*map, "Width", "40"));
    EXPECT_EQ(port.memory[0], 40);
    EXPECT_TRUE(set_from_text(*map, "Exposure", "250.5"));
    EXPECT_EQ(map->get<Float>("Exposure")->get(), 250.5);
    EXPECT_TRUE(set_from_text(*map, "Reverse", "true"));
    EXPECT_EQ(port.memory[1], 3);
    EXPECT_TRUE(set_from_text(*map, "Reverse", "0"));
    EXPECT_EQ(port.memory[1], 1);
    EXPECT_TRUE(set_from_text(*map, "Mode", "Fast"));
    EXPECT_EQ(port.memory[2], 7);
    EXPECT_TRUE(set_from_text(*map, "UserName", "wrist"));
    EXPECT_EQ(map->get<String>("UserName")->get(), "wrist");
    EXPECT_TRUE(set_from_text(*map, "Start", ""));
    EXPECT_EQ(port.memory[3], 1);
}

TEST_F(SetFromText, NamesTheFeatureInEachError)
{
    EXPECT_EQ(set_from_text(*map, "Width", "4x").error().detail, "Width: 4x is not an integer");
    EXPECT_EQ(set_from_text(*map, "Exposure", "fast").error().detail, "Exposure: fast is not a number");
    EXPECT_EQ(set_from_text(*map, "Reverse", "yes").error().detail, "Reverse: yes is not a boolean");
    EXPECT_TRUE(set_from_text(*map, "Width", "8").error().detail.starts_with("Width=8: "));
    EXPECT_TRUE(set_from_text(*map, "Mode", "Medium").error().detail.starts_with("Mode=Medium: "));
    EXPECT_TRUE(set_from_text(*map, "Height", "16").error().detail.starts_with("Height=16: "));
    EXPECT_EQ(port.memory[0], 0);
}

TEST_F(SetFromText, KeepsTheErrorCode)
{
    EXPECT_EQ(set_from_text(*map, "Width", "4x").error().code, Errc::invalid_value);
    EXPECT_EQ(set_from_text(*map, "Width", "8").error().code, Errc::out_of_range);
    EXPECT_EQ(set_from_text(*map, "Height", "16").error().code, Errc::not_available);
    port.failure = make_error_code(Errc::busy);
    auto const busy = set_from_text(*map, "Width", "40");
    EXPECT_EQ(busy.error().code, Errc::busy);
    EXPECT_TRUE(busy.error().detail.starts_with("Width=40: "));
}

TEST_F(SetFromText, ToTextReadsBackWhatItWrote)
{
    for (auto [name, text] : {std::pair{"Width", "40"}, {"Exposure", "250.5"}, {"Reverse", "true"}, {"Mode", "Fast"}, {"UserName", "wrist"}})
    {
        ASSERT_TRUE(set_from_text(*map, name, text)) << name;
        EXPECT_EQ(to_text(*map->get(name)), text);
    }
    EXPECT_EQ(to_text(*map->get("Start")).error().code, Errc::not_available);
}
