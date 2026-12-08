#include "helpers.h"

namespace kickcam::genapi
{
    std::string description(std::string_view nodes)
    {
        std::string xml = R"(<?xml version="1.0" encoding="utf-8"?>
<RegisterDescription ModelName="Test" VendorName="KickCam" StandardNameSpace="None"
    SchemaMajorVersion="1" SchemaMinorVersion="1" SchemaSubMinorVersion="0"
    MajorVersion="1" MinorVersion="0" SubMinorVersion="0"
    ProductGuid="00000000-0000-0000-0000-000000000000" VersionGuid="00000000-0000-0000-0000-000000000000"
    xmlns="http://www.genicam.org/GenApi/Version_1_1">
    <Port Name="Device"/>
)";
        xml += nodes;
        xml += "\n</RegisterDescription>\n";
        return xml;
    }

    testing::AssertionResult NodeMapTest::parse(std::string_view nodes)
    {
        auto parsed = NodeMap::parse(description(nodes), port);
        if (not parsed)
        {
            return testing::AssertionFailure() << parsed.error().message();
        }
        map.emplace(std::move(*parsed));
        return testing::AssertionSuccess();
    }
}
