#include <format>

#include "XmlWriter.h"

namespace kickcam
{
    std::string escape(std::string_view text)
    {
        std::string escaped;
        for (char c : text)
        {
            switch (c)
            {
                case '&':  { escaped += "&amp;";  break; }
                case '<':  { escaped += "&lt;";   break; }
                case '>':  { escaped += "&gt;";   break; }
                case '"':  { escaped += "&quot;"; break; }
                case '\'': { escaped += "&apos;"; break; }
                default:
                {
                    // XML 1.0 forbids the other control characters.
                    if (static_cast<unsigned char>(c) >= 0x20 or c == '\t' or c == '\n')
                    {
                        escaped += c;
                    }
                    break;
                }
            }
        }
        return escaped;
    }

    std::string register_description(std::string_view model, std::string_view vendor)
    {
        return std::format(R"(<?xml version="1.0" encoding="utf-8"?>
<RegisterDescription ModelName="{}" VendorName="{}" StandardNameSpace="None"
    SchemaMajorVersion="1" SchemaMinorVersion="1" SchemaSubMinorVersion="0"
    MajorVersion="1" MinorVersion="0" SubMinorVersion="0"
    ProductGuid="00000000-0000-0000-0000-000000000000" VersionGuid="00000000-0000-0000-0000-000000000000"
    xmlns="http://www.genicam.org/GenApi/Version_1_1">
)", escape(model), escape(vendor));
    }

    void int_reg(std::string& xml, std::string_view name, uint64_t address, int length, std::string_view access, bool is_signed)
    {
        std::string_view sign = "Unsigned";
        if (is_signed)
        {
            sign = "Signed";
        }
        xml += std::format(R"(    <IntReg Name="{}">
        <Address>0x{:04X}</Address>
        <Length>{}</Length>
        <AccessMode>{}</AccessMode>
        <pPort>Device</pPort>
        <Cachable>NoCache</Cachable>
        <Sign>{}</Sign>
        <Endianess>LittleEndian</Endianess>
    </IntReg>
)", name, address, length, access, sign);
    }

    void float_reg(std::string& xml, std::string_view name, uint64_t address, std::string_view access)
    {
        xml += std::format(R"(    <FloatReg Name="{}">
        <Address>0x{:04X}</Address>
        <Length>8</Length>
        <AccessMode>{}</AccessMode>
        <pPort>Device</pPort>
        <Cachable>NoCache</Cachable>
        <Endianess>LittleEndian</Endianess>
    </FloatReg>
)", name, address, access);
    }

    void string_node(std::string& xml, std::string_view name, std::string_view value)
    {
        xml += std::format(R"(    <String Name="{}">
        <ImposedAccessMode>RO</ImposedAccessMode>
        <Value>{}</Value>
    </String>
)", name, escape(value));
    }

    void category(std::string& xml, std::string_view name, std::vector<std::string> const& features)
    {
        xml += std::format("    <Category Name=\"{}\">\n", name);
        for (std::string const& feature : features)
        {
            xml += std::format("        <pFeature>{}</pFeature>\n", feature);
        }
        xml += "    </Category>\n";
    }

    void enumeration(std::string& xml, std::string_view name, std::string_view head, std::vector<XmlEntry> const& entries,
                     std::string_view value)
    {
        xml += std::format("    <Enumeration Name=\"{}\">\n{}", name, head);
        for (XmlEntry const& entry : entries)
        {
            xml += std::format("        <EnumEntry Name=\"{}\">\n", entry.name);
            if (not entry.display_name.empty())
            {
                xml += std::format("            <DisplayName>{}</DisplayName>\n", escape(entry.display_name));
            }
            xml += std::format("            <Value>{}</Value>\n        </EnumEntry>\n", entry.value);
        }
        xml += std::format("        <pValue>{}</pValue>\n    </Enumeration>\n", value);
    }
}
