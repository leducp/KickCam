#include <gtest/gtest.h>

#include <format>

#include "genapi/Formula.h"
#include "genapi/Nodes.h"
#include "helpers.h"

using namespace kickcam::genapi;

namespace
{
    std::string parse_error(std::string_view nodes)
    {
        MemoryPort port;
        auto map = NodeMap::parse(description(nodes), port);
        if (map)
        {
            return "parsed";
        }
        return map.error().detail;
    }

    std::string chain(std::size_t length)
    {
        std::string nodes;
        for (std::size_t i = 0; i + 1 < length; ++i)
        {
            nodes += std::format(R"(<Integer Name="N{}"><pValue>N{}</pValue></Integer>)", i, i + 1);
        }
        nodes += std::format(R"(<Integer Name="N{}"><Value>1</Value></Integer>)", length - 1);
        return nodes;
    }

    std::string sum(std::string_view first, std::size_t height)
    {
        std::string text{first};
        for (std::size_t i = 1; i < height; ++i)
        {
            text += "+1";
        }
        return text;
    }
}

TEST(Parser, RejectsMalformedXml)
{
    MemoryPort port;
    auto map = NodeMap::parse("<RegisterDescription>", port);
    ASSERT_FALSE(map);
    EXPECT_TRUE(map.error().detail.starts_with("XML: "));
}

TEST(Parser, RejectsAnotherRoot)
{
    MemoryPort port;
    auto map = NodeMap::parse("<Camera/>", port);
    ASSERT_FALSE(map);
    EXPECT_EQ(map.error().detail, "XML: root element is <Camera>, not <RegisterDescription>");
}

TEST(Parser, RejectsADocumentWithoutElements)
{
    MemoryPort port;
    auto map = NodeMap::parse("<?xml version=\"1.0\"?><!-- only a comment -->", port);
    ASSERT_FALSE(map);
    EXPECT_EQ(map.error().detail, "XML: no root element");
}

TEST(Parser, ReadsTheSchemaVersion)
{
    MemoryPort port;
    auto map = NodeMap::parse(description(""), port);
    ASSERT_TRUE(map) << map.error().message();
    EXPECT_EQ(map->schema_version(), (SchemaVersion{1, 1, 0}));
}

TEST(Parser, RejectsARootWithoutSchemaVersion)
{
    MemoryPort port;
    auto map = NodeMap::parse("<RegisterDescription SchemaMajorVersion=\"1\"/>", port);
    ASSERT_FALSE(map);
    EXPECT_EQ(map.error().detail, "XML: <RegisterDescription> lacks its SchemaMajorVersion, SchemaMinorVersion or SchemaSubMinorVersion");
}

TEST(Parser, NamesUnsupportedNodeTypes)
{
    EXPECT_EQ(parse_error(R"(<ConfRom Name="Rom"><Unit>0</Unit><Address>0</Address><Length>4</Length><pPort>Device</pPort></ConfRom>)"),
              "ConfRom 'Rom': unsupported node type");
}

TEST(Parser, NamesUnsupportedElements)
{
    EXPECT_EQ(parse_error(R"(<Integer Name="Width"><Value>1</Value><pFeature>Height</pFeature></Integer>
                             <Integer Name="Height"><Value>1</Value></Integer>)"),
              "Integer 'Width': unsupported element <pFeature>");
}

TEST(Parser, NamesUnknownReferences)
{
    EXPECT_EQ(parse_error(R"(<Integer Name="Width"><pValue>Missing</pValue></Integer>)"),
              "Integer 'Width': unknown node 'Missing' in <pValue>");
}

TEST(Parser, RejectsReferencesOfTheWrongType)
{
    EXPECT_EQ(parse_error(R"(<Integer Name="Width"><pValue>Model</pValue></Integer>
                             <String Name="Model"><Value>KC1</Value></String>)"),
              "Integer 'Width': <pValue> 'Model' is not an integer, float, enumeration or boolean");
    EXPECT_EQ(parse_error(R"(<Float Name="Gain"><pValue>Model</pValue></Float>
                             <String Name="Model"><Value>KC1</Value></String>)"),
              "Float 'Gain': <pValue> 'Model' is not a float, integer or enumeration");
    EXPECT_EQ(parse_error(R"(<String Name="Model"><pValue>Width</pValue></String>
                             <Integer Name="Width"><Value>1</Value></Integer>)"),
              "String 'Model': <pValue> 'Width' is not a string");
    EXPECT_EQ(parse_error(R"(<IntReg Name="Width"><Address>0</Address><Length>4</Length><pPort>Height</pPort></IntReg>
                             <Integer Name="Height"><Value>1</Value></Integer>)"),
              "IntReg 'Width': <pPort> 'Height' is not a port");
}

TEST(Parser, RejectsDuplicateAndMissingNames)
{
    EXPECT_EQ(parse_error(R"(<Integer Name="Width"><Value>1</Value></Integer>
                             <Integer Name="Width"><Value>2</Value></Integer>)"),
              "Integer 'Width': duplicate name");
    EXPECT_EQ(parse_error(R"(<Integer><Value>1</Value></Integer>)"), "Integer '': no Name attribute");
}

TEST(Parser, NamesInvalidNumbers)
{
    EXPECT_EQ(parse_error(R"(<Integer Name="Width"><Value>12a</Value></Integer>)"),
              "Integer 'Width': invalid integer '12a' in <Value>");
    EXPECT_EQ(parse_error(R"(<Float Name="Gain"><Value>1.5.2</Value></Float>)"),
              "Float 'Gain': invalid float '1.5.2' in <Value>");
    EXPECT_EQ(parse_error(R"(<IntReg Name="Width"><Address>0</Address><Length>4</Length><AccessMode>RX</AccessMode><pPort>Device</pPort></IntReg>)"),
              "IntReg 'Width': invalid access mode 'RX' in <AccessMode>");
}

TEST(Parser, ReadsHexAndNegativeIntegers)
{
    MemoryPort port;
    auto map = NodeMap::parse(description(R"(<Integer Name="Hex"><Value>0x1F</Value></Integer>
                                              <Integer Name="Negative"><Value> -5 </Value></Integer>
                                              <Integer Name="Full"><Value>0xFFFFFFFFFFFFFFFF</Value></Integer>)"), port);
    ASSERT_TRUE(map) << map.error().message();
    EXPECT_EQ(map->get<Integer>("Hex")->get(), 31);
    EXPECT_EQ(map->get<Integer>("Negative")->get(), -5);
    EXPECT_EQ(map->get<Integer>("Full")->get(), -1);
}

TEST(Parser, FlattensGroupsAndResolvesForwardReferences)
{
    MemoryPort port;
    auto map = NodeMap::parse(description(R"(<Group Comment="Image"><Group Comment="Size">
                                                <Integer Name="Width"><pValue>WidthReg</pValue></Integer>
                                              </Group></Group>
                                              <IntReg Name="WidthReg"><Address>0</Address><Length>1</Length><pPort>Device</pPort></IntReg>)"), port);
    ASSERT_TRUE(map) << map.error().message();
    port.store(0, {42});
    EXPECT_EQ(map->get<Integer>("Width")->get(), 42);
}

TEST(Parser, AcceptsDescriptiveElements)
{
    MemoryPort port;
    auto map = NodeMap::parse(description(R"(<Integer Name="Width" NameSpace="Standard">
                                                <ToolTip>Width of the image</ToolTip>
                                                <Description>Width of the image</Description>
                                                <DisplayName>Width</DisplayName>
                                                <Visibility>Beginner</Visibility>
                                                <pInvalidator>Width</pInvalidator>
                                                <Value>640</Value>
                                                <Unit>px</Unit>
                                                <Representation>Linear</Representation>
                                              </Integer>)"), port);
    ASSERT_TRUE(map) << map.error().message();
    EXPECT_EQ(map->get<Integer>("Width")->get(), 640);
}

TEST(Parser, KeepsTheUnitOfNumericNodes)
{
    MemoryPort port;
    auto map = NodeMap::parse(description(R"(<Float Name="Exposure"><Value>10</Value><Unit> us </Unit></Float>
                                              <Converter Name="Gain"><FormulaTo>FROM</FormulaTo><FormulaFrom>TO</FormulaFrom>
                                                <pValue>GainReg</pValue><Unit>dB</Unit></Converter>
                                              <IntReg Name="GainReg"><Address>0</Address><Length>1</Length><pPort>Device</pPort><Unit>raw</Unit></IntReg>
                                              <StructReg Comment="Flags"><Address>0</Address><Length>1</Length><pPort>Device</pPort>
                                                <StructEntry Name="Level"><Bit>0</Bit><Unit>V</Unit></StructEntry></StructReg>
                                              <Integer Name="Count"><Value>1</Value></Integer>)"), port);
    ASSERT_TRUE(map) << map.error().message();
    EXPECT_EQ(map->get<Float>("Exposure")->unit(), "us");
    EXPECT_EQ(map->get<Float>("Gain")->unit(), "dB");
    EXPECT_EQ(map->get<Integer>("GainReg")->unit(), "raw");
    EXPECT_EQ(map->get<Integer>("Level")->unit(), "V");
    EXPECT_EQ(map->get<Integer>("Count")->unit(), "");
}

TEST(Parser, ChecksRegisterDefinitions)
{
    EXPECT_EQ(parse_error(R"(<IntReg Name="Width"><Address>0</Address><Length>4</Length></IntReg>)"),
              "IntReg 'Width': no <pPort>");
    EXPECT_EQ(parse_error(R"(<StringReg Name="Model"><Address>0</Address><pPort>Device</pPort></StringReg>)"),
              "StringReg 'Model': no <Length>");
    EXPECT_EQ(parse_error(R"(<IntReg Name="Width"><Address>0</Address><Length>16</Length><pPort>Device</pPort></IntReg>)"),
              "IntReg 'Width': length above 8 bytes");
    EXPECT_EQ(parse_error(R"(<IntReg Name="Width"><Address>0</Address><Length>0x20000000</Length><pPort>Device</pPort></IntReg>)"),
              "IntReg 'Width': length above 8 bytes");
    EXPECT_EQ(parse_error(R"(<FloatReg Name="Gain"><Address>0</Address><Length>0x2000000000000000</Length><pPort>Device</pPort></FloatReg>)"),
              "FloatReg 'Gain': length above 8 bytes");
    EXPECT_EQ(parse_error(R"(<FloatReg Name="Gain"><Address>0</Address><Length>2</Length><pPort>Device</pPort></FloatReg>)"),
              "FloatReg 'Gain': length is not 4 or 8 bytes");
    EXPECT_EQ(parse_error(R"(<MaskedIntReg Name="Flag"><Address>0</Address><Length>4</Length><pPort>Device</pPort></MaskedIntReg>)"),
              "MaskedIntReg 'Flag': no <Bit>, or no <LSB> and <MSB>");
    EXPECT_EQ(parse_error(R"(<MaskedIntReg Name="Flag"><Address>0</Address><Length>1</Length><pPort>Device</pPort><LSB>2</LSB><MSB>9</MSB></MaskedIntReg>)"),
              "MaskedIntReg 'Flag': invalid bit range");
    EXPECT_EQ(parse_error(R"(<MaskedIntReg Name="Flag"><Address>0</Address><Length>4</Length><pPort>Device</pPort>
                             <LSB>9223372036854775807</LSB><MSB>0</MSB><Endianess>BigEndian</Endianess></MaskedIntReg>)"),
              "MaskedIntReg 'Flag': invalid bit range");
    EXPECT_EQ(parse_error(R"(<IntReg Name="Width"><Address>0</Address><pLength>Size</pLength><Length>4</Length><pPort>Device</pPort></IntReg>
                             <Integer Name="Size"><Value>4</Value></Integer>)"),
              "IntReg 'Width': unsupported element <pLength>");
    EXPECT_EQ(parse_error(R"(<FloatReg Name="Gain"><Address>0</Address><Length>4</Length><pLength>Size</pLength><pPort>Device</pPort></FloatReg>
                             <Integer Name="Size"><Value>4</Value></Integer>)"),
              "FloatReg 'Gain': unsupported element <pLength>");
}

TEST(Parser, ChecksFormulaNodes)
{
    EXPECT_EQ(parse_error(R"(<SwissKnife Name="Gain"><Formula>X + 1</Formula></SwissKnife>)"),
              "SwissKnife 'Gain': <Formula>: unknown name 'X'");
    EXPECT_EQ(parse_error(R"(<SwissKnife Name="Gain"><Constant Name="A">1</Constant></SwissKnife>)"),
              "SwissKnife 'Gain': no <Formula>");
    EXPECT_EQ(parse_error(R"(<SwissKnife Name="Gain"><Expression Name="E">1 +</Expression><Formula>E</Formula></SwissKnife>)"),
              "SwissKnife 'Gain': <Expression>: unexpected end");
    EXPECT_EQ(parse_error(R"(<Converter Name="Gain"><FormulaTo>FROM</FormulaTo><pValue>Raw</pValue></Converter>
                             <Integer Name="Raw"><Value>1</Value></Integer>)"),
              "Converter 'Gain': no <FormulaFrom>");
    EXPECT_EQ(parse_error(R"(<IntSwissKnife Name="Gain"><pVariable Name="M.Entry.Mono16">Mode</pVariable><Formula>1</Formula></IntSwissKnife>
                             <Enumeration Name="Mode"><EnumEntry Name="Mono8"><Value>1</Value></EnumEntry><Value>1</Value></Enumeration>)"),
              "IntSwissKnife 'Gain': unknown entry 'Mono16' in <pVariable>");
    EXPECT_EQ(parse_error(R"(<IntSwissKnife Name="Gain"><pVariable Name="M.Max">Mode</pVariable><Formula>1</Formula></IntSwissKnife>
                             <Enumeration Name="Mode"><EnumEntry Name="Mono8"><Value>1</Value></EnumEntry><Value>1</Value></Enumeration>)"),
              "IntSwissKnife 'Gain': <pVariable> 'M.Max' needs an integer or a float");
    EXPECT_EQ(parse_error(R"(<IntSwissKnife Name="Gain"><pVariable Name="W.AccessMode">Width</pVariable><Formula>1</Formula></IntSwissKnife>
                             <Integer Name="Width"><Value>1</Value></Integer>)"),
              "IntSwissKnife 'Gain': unsupported <pVariable> 'W.AccessMode'");
}

TEST(Parser, RejectsTextSplitByACommentOrCdata)
{
    EXPECT_EQ(parse_error(R"(<IntSwissKnife Name="Sum"><Formula>1 <!-- base --> + 2</Formula></IntSwissKnife>)"),
              "IntSwissKnife 'Sum': split text in <Formula>");
    EXPECT_EQ(parse_error(R"(<IntSwissKnife Name="Both"><Formula>(1 &gt; 0) <![CDATA[&&]]> (2 &lt; 3)</Formula></IntSwissKnife>)"),
              "IntSwissKnife 'Both': split text in <Formula>");
    EXPECT_EQ(parse_error(R"(<IntSwissKnife Name="Both"><Formula>
                                 <!-- note --><![CDATA[ (1 > 0) && (2 < 3) ]]>
                             </Formula></IntSwissKnife>)"),
              "parsed");
}

TEST(Parser, RejectsExpressionsThatUseThemselvesOrLaterOnes)
{
    EXPECT_EQ(parse_error(R"(<SwissKnife Name="Gain"><Expression Name="E">E + 1</Expression><Formula>E</Formula></SwissKnife>)"),
              "SwissKnife 'Gain': <Expression> 'E' uses 'E', which is not an earlier <Expression>");
    EXPECT_EQ(parse_error(R"(<IntSwissKnife Name="Gain"><Expression Name="A">B * 2</Expression><Expression Name="B">A</Expression>
                                 <Formula>A</Formula></IntSwissKnife>)"),
              "IntSwissKnife 'Gain': <Expression> 'A' uses 'B', which is not an earlier <Expression>");
    EXPECT_EQ(parse_error(R"(<Converter Name="Gain"><Expression Name="A">TO + A</Expression><FormulaTo>A</FormulaTo><FormulaFrom>TO</FormulaFrom>
                                 <pValue>Raw</pValue></Converter>
                             <Integer Name="Raw"><Value>1</Value></Integer>)"),
              "Converter 'Gain': <Expression> 'A' uses 'A', which is not an earlier <Expression>");
    EXPECT_EQ(parse_error(R"(<IntSwissKnife Name="Gain"><Expression Name="A">2</Expression><Expression Name="B">A * 2</Expression>
                                 <Formula>B</Formula></IntSwissKnife>)"),
              "parsed");
}

TEST(Parser, ChecksIndexesAndStructs)
{
    EXPECT_EQ(parse_error(R"(<Integer Name="Gain"><pIndex>Selector</pIndex><ValueIndexed Index="x">1</ValueIndexed><ValueDefault>0</ValueDefault></Integer>
                             <Integer Name="Selector"><Value>0</Value></Integer>)"),
              "Integer 'Gain': invalid Index 'x' in <ValueIndexed>");
    EXPECT_EQ(parse_error(R"(<IntReg Name="Gain"><Address>0</Address><pIndex pOffset="Nope">Selector</pIndex><Length>1</Length><pPort>Device</pPort></IntReg>
                             <Integer Name="Selector"><Value>0</Value></Integer>)"),
              "IntReg 'Gain': unknown integer 'Nope' in pOffset");
    EXPECT_EQ(parse_error(R"(<StructReg Comment="Flags"><Address>0</Address><Length>1</Length><pPort>Device</pPort><Shape>Round</Shape>
                                 <StructEntry Name="Enable"><Bit>0</Bit></StructEntry></StructReg>)"),
              "StructReg 'Flags': unsupported element <Shape>");
    EXPECT_EQ(parse_error(R"(<StructReg Comment="Flags"><Address>0</Address><Length>1</Length><pPort>Device</pPort>
                                 <StructEntry><Bit>0</Bit></StructEntry></StructReg>)"),
              "StructEntry '': no Name attribute");
}

TEST(Parser, RejectsCyclesOfReferences)
{
    EXPECT_EQ(parse_error(R"(<Integer Name="A"><pValue>B</pValue></Integer>
                             <Integer Name="B"><pValue>A</pValue></Integer>)"),
              "cycle in references: A -> B -> A");
    EXPECT_EQ(parse_error(R"(<Integer Name="A"><pIsAvailable>A</pIsAvailable><Value>1</Value></Integer>)"),
              "cycle in references: A -> A");
    EXPECT_EQ(parse_error(R"(<IntSwissKnife Name="K"><pVariable Name="X">I</pVariable><Formula>X</Formula></IntSwissKnife>
                             <Integer Name="I"><pValue>K</pValue></Integer>)"),
              "cycle in references: K -> I -> K");
    EXPECT_EQ(parse_error(R"(<Integer Name="A"><pValue>B</pValue><pMax>C</pMax></Integer>
                             <Integer Name="B"><pValue>C</pValue></Integer>
                             <Integer Name="C"><Value>1</Value></Integer>)"),
              "parsed");
    EXPECT_EQ(parse_error(R"(<Port Name="Bridge"><pIsAvailable>R</pIsAvailable></Port>
                             <IntReg Name="R"><Address>0</Address><Length>4</Length><pPort>Bridge</pPort></IntReg>)"),
              "cycle in references: Bridge -> R -> Bridge");
}

TEST(Parser, BoundsTheDepthOfReferences)
{
    std::size_t const depth = NodeMap::MAX_DEPTH;
    MemoryPort port;
    auto map = NodeMap::parse(description(chain(depth)), port);
    ASSERT_TRUE(map) << map.error().message();
    EXPECT_EQ(map->get<Integer>("N0")->get(), 1);

    EXPECT_EQ(parse_error(chain(depth + 1)), "Integer 'N0': references and formulas nest deeper than 512 levels");
}

TEST(Parser, WeighsTheFormulasOfAReference)
{
    // Both the expression and formula contribute Formula::MAX_DEPTH to the knife's read depth.
    std::size_t const remaining = NodeMap::MAX_DEPTH - 1 - 2 * Formula::MAX_DEPTH;
    std::string const knife = std::format(R"(<IntSwissKnife Name="K"><pVariable Name="X">N0</pVariable>
                                                 <Expression Name="E">{}</Expression><Formula>{}</Formula></IntSwissKnife>)",
                                          sum("X", Formula::MAX_DEPTH), sum("E", Formula::MAX_DEPTH));
    MemoryPort port;
    auto map = NodeMap::parse(description(knife + chain(remaining)), port);
    ASSERT_TRUE(map) << map.error().message();
    EXPECT_EQ(map->get<Integer>("K")->get(), static_cast<int64_t>(2 * Formula::MAX_DEPTH - 1));

    EXPECT_EQ(parse_error(knife + chain(remaining + 1)), "IntSwissKnife 'K': references and formulas nest deeper than 512 levels");
}

TEST(Parser, WeighsOnlyTheDeepestEvaluationOfANode)
{
    // A converter evaluates one of its formulas; a knife's formula reads independent expressions one at a time.
    std::size_t const remaining = NodeMap::MAX_DEPTH - 1 - Formula::MAX_DEPTH;
    std::string const converter = std::format(R"(<IntConverter Name="C"><FormulaTo>{}</FormulaTo><FormulaFrom>{}</FormulaFrom><pValue>N0</pValue></IntConverter>)",
                                              sum("FROM", Formula::MAX_DEPTH), sum("TO", Formula::MAX_DEPTH));
    MemoryPort port;
    auto map = NodeMap::parse(description(converter + chain(remaining)), port);
    ASSERT_TRUE(map) << map.error().message();
    EXPECT_EQ(map->get<Integer>("C")->get(), static_cast<int64_t>(Formula::MAX_DEPTH));
    EXPECT_EQ(parse_error(converter + chain(remaining + 1)), "IntConverter 'C': references and formulas nest deeper than 512 levels");

    std::string knife = R"(<IntSwissKnife Name="K"><pVariable Name="X">N0</pVariable>)";
    for (int i = 0; i < 4; ++i)
    {
        knife += std::format(R"(<Expression Name="E{}">{}</Expression>)", i, sum("X", Formula::MAX_DEPTH));
    }
    knife += "<Formula>E0 + E1 + E2 + E3</Formula></IntSwissKnife>";
    map = NodeMap::parse(description(knife + chain(remaining - 4)), port);
    ASSERT_TRUE(map) << map.error().message();
    EXPECT_EQ(map->get<Integer>("K")->get(), static_cast<int64_t>(4 * Formula::MAX_DEPTH));
    EXPECT_EQ(parse_error(knife + chain(remaining - 3)), "IntSwissKnife 'K': references and formulas nest deeper than 512 levels");
}

TEST(Parser, RejectsReferencesThatWouldOverflowTheStack)
{
    EXPECT_EQ(parse_error(chain(30000)), "Integer 'N29487': references and formulas nest deeper than 512 levels");

    std::string knives;
    for (int i = 0; i < 1024; ++i)
    {
        knives += std::format(R"(<IntSwissKnife Name="K{}"><pVariable Name="X">K{}</pVariable><Formula>{}</Formula></IntSwissKnife>)",
                              i, i + 1, sum("X", 100));
    }
    knives += R"(<Integer Name="K1024"><Value>1</Value></Integer>)";
    EXPECT_EQ(parse_error(knives), "IntSwissKnife 'K1018': references and formulas nest deeper than 512 levels");
}

TEST(Parser, RejectsSwappedPorts)
{
    EXPECT_EQ(parse_error(R"(<Port Name="Swapped"><SwapEndianess>Yes</SwapEndianess></Port>)"),
              "Port 'Swapped': unsupported <SwapEndianess> Yes");
}

TEST(Parser, KeepsTheEventIdOfPorts)
{
    MemoryPort port;
    auto map = NodeMap::parse(description(R"(<Port Name="Event"><EventID>9C42</EventID></Port>)"), port);
    ASSERT_TRUE(map) << map.error().message();
    auto const* event = dynamic_cast<PortNode const*>(map->get("Event"));
    ASSERT_NE(event, nullptr);
    EXPECT_EQ(event->event_id, 0x9C42u);
    EXPECT_EQ(dynamic_cast<PortNode const*>(map->get("Device"))->event_id, std::nullopt);

    EXPECT_EQ(parse_error(R"(<Port Name="Bad"><EventID>0x12</EventID></Port>)"), "Port 'Bad': invalid hex '0x12' in <EventID>");
}

TEST(Parser, LooksUpNodesByNameAndType)
{
    MemoryPort port;
    auto map = NodeMap::parse(description(R"(<Integer Name="Width"><Value>640</Value></Integer>)"), port);
    ASSERT_TRUE(map) << map.error().message();
    EXPECT_NE(map->get("Width"), nullptr);
    EXPECT_NE(map->get<Integer>("Width"), nullptr);
    EXPECT_EQ(map->get<Float>("Width"), nullptr);
    EXPECT_EQ(map->get("Height"), nullptr);
    EXPECT_EQ(map->get("Width")->name(), "Width");
}

TEST(Parser, KeepsEnumEntriesOutOfTheMap)
{
    MemoryPort port;
    auto map = NodeMap::parse(description(R"(<Enumeration Name="ExposureAuto"><EnumEntry Name="Off"><Value>0</Value></EnumEntry><Value>0</Value></Enumeration>
                                              <Enumeration Name="GainAuto"><EnumEntry Name="Off"><Value>0</Value></EnumEntry><Value>0</Value></Enumeration>)"), port);
    ASSERT_TRUE(map) << map.error().message();
    EXPECT_EQ(map->get("Off"), nullptr);
}
