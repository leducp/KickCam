#include <array>
#include <cassert>
#include <format>
#include <initializer_list>
#include <span>
#include <utility>

#include <tinyxml2.h>

#include "gev/Bootstrap.h"
#include "gev/ServedXml.h"

namespace kickcam::gev
{
    namespace
    {
        constexpr uint16_t PACKET_SIZE_MIN = 576;
        constexpr std::string_view STANDARD = " NameSpace=\"Standard\"";
        constexpr std::string_view VERSION_GUID = "VersionGuid=\"";
        constexpr std::string_view ZERO_GUID = "00000000-0000-0000-0000-000000000000";

        constexpr std::array<std::string_view, 3> REPLACED{"DeviceTLType", "DeviceSerialNumber", "DeviceUserID"};
        constexpr std::array<std::string_view, 15> TRANSPORT{
            "GevSCPSPacketSize", "GevSCPSFireTestPacket", "GevSCPSDoNotFragment", "GevSCPD", "GevSCDA", "GevSCPHostPort",
            "GevSCSP", "GevCCP", "GevHeartbeatTimeout", "GevTimestampTickFrequency", "GevGVSPExtendedIDMode",
            "TimestampLatch", "TimestampLatchValue", "GevTimestampControlLatch", "GevTimestampValue"};

        uint64_t fnv1a(std::string_view text)
        {
            uint64_t hash = 0xCBF2'9CE4'8422'2325;
            for (char c : text)
            {
                hash ^= static_cast<uint8_t>(c);
                hash *= 0x0000'0100'0000'01B3;
            }
            return hash;
        }

        std::string register_body(uint32_t address, int length, std::string_view access)
        {
            return std::format(R"(        <Address>0x{:04X}</Address>
        <Length>{}</Length>
        <AccessMode>{}</AccessMode>
        <pPort>Device</pPort>
        <Cachable>NoCache</Cachable>
)", address, length, access);
        }

        std::string int_reg(std::string_view name, std::string_view space, uint32_t address, int length, std::string_view access)
        {
            return std::format("    <IntReg Name=\"{}\"{}>\n{}        <Endianess>BigEndian</Endianess>\n    </IntReg>\n", name,
                               space, register_body(address, length, access));
        }

        // Big-endian bit numbers: bit 0 is the most significant.
        std::string masked_reg(std::string_view name, std::string_view space, uint32_t address, int lsb, int msb, std::string_view access)
        {
            return std::format(R"(    <MaskedIntReg Name="{}"{}>
{}        <LSB>{}</LSB>
        <MSB>{}</MSB>
        <Endianess>BigEndian</Endianess>
    </MaskedIntReg>
)", name, space, register_body(address, 4, access), lsb, msb);
        }

        std::string string_reg(std::string_view name, uint32_t address, int length, std::string_view access)
        {
            return std::format("    <StringReg Name=\"{}\"{}>\n{}    </StringReg>\n", name, STANDARD, register_body(address, length, access));
        }

        std::string boolean(std::string_view name, std::string_view value)
        {
            return std::format("    <Boolean Name=\"{}\"{}>\n        <pValue>{}</pValue>\n    </Boolean>\n", name, STANDARD, value);
        }

        std::string command(std::string_view name, std::string_view value, uint32_t command_value)
        {
            return std::format("    <Command Name=\"{}\"{}>\n        <pValue>{}</pValue>\n        <CommandValue>{}</CommandValue>\n    </Command>\n",
                               name, STANDARD, value, command_value);
        }

        // value: the <pValue> or <Value> element.
        std::string enumeration(std::string_view name, std::initializer_list<std::pair<std::string_view, int>> entries, std::string_view value)
        {
            std::string xml = std::format("    <Enumeration Name=\"{}\"{}>\n", name, STANDARD);
            for (auto const& [entry, number] : entries)
            {
                xml += std::format("        <EnumEntry Name=\"{}\">\n            <Value>{}</Value>\n        </EnumEntry>\n", entry, number);
            }
            xml += std::format("        {}\n    </Enumeration>\n", value);
            return xml;
        }

        std::string added(uint16_t max_packet_size, bool extended_ids_only)
        {
            using namespace bootstrap;
            std::string_view extended_ids_access = "RW";
            if (extended_ids_only)
            {
                extended_ids_access = "RO";
            }

            std::string xml = "<RegisterDescription>\n";
            xml += std::format(R"(    <Integer Name="GevSCPSPacketSize"{}>
        <pValue>GevSCPSPacketSizeReg</pValue>
        <Min>{}</Min>
        <Max>{}</Max>
        <Inc>1</Inc>
    </Integer>
)", STANDARD, PACKET_SIZE_MIN, max_packet_size);
            xml += masked_reg("GevSCPSPacketSizeReg", "", SCPS, 31, 16, "RW");
            xml += boolean("GevSCPSFireTestPacket", "GevSCPSFireTestPacketReg");
            xml += masked_reg("GevSCPSFireTestPacketReg", "", SCPS, 0, 0, "RW");
            xml += boolean("GevSCPSDoNotFragment", "GevSCPSDoNotFragmentReg");
            xml += masked_reg("GevSCPSDoNotFragmentReg", "", SCPS, 1, 1, "RW");
            xml += int_reg("GevSCPD", STANDARD, SCPD, 4, "RW");
            xml += int_reg("GevSCDA", STANDARD, SCDA, 4, "RW");
            xml += masked_reg("GevSCPHostPort", STANDARD, SCP, 31, 16, "RW");
            xml += masked_reg("GevSCSP", STANDARD, SCSP, 31, 16, "RO");

            xml += enumeration("GevCCP", {{"OpenAccess", 0}, {"ExclusiveAccess", 1}, {"ControlAccess", 2}}, "<pValue>GevCCPReg</pValue>");
            xml += int_reg("GevCCPReg", "", CCP, 4, "RW");
            xml += int_reg("GevHeartbeatTimeout", STANDARD, HEARTBEAT_TIMEOUT, 4, "RW");
            xml += int_reg("GevTimestampTickFrequency", STANDARD, TIMESTAMP_TICK_FREQUENCY_HIGH, 8, "RO");
            xml += enumeration("GevGVSPExtendedIDMode", {{"Off", 0}, {"On", 1}}, "<pValue>GevGVSPExtendedIDModeReg</pValue>");
            xml += masked_reg("GevGVSPExtendedIDModeReg", "", STREAMING_CONFIGURATION, 1, 1, extended_ids_access);

            xml += command("TimestampLatch", "GevTimestampControlReg", TIMESTAMP_LATCH);
            xml += command("GevTimestampControlLatch", "GevTimestampControlReg", TIMESTAMP_LATCH);
            xml += int_reg("GevTimestampControlReg", "", TIMESTAMP_CONTROL, 4, "WO");
            xml += int_reg("TimestampLatchValue", STANDARD, TIMESTAMP_VALUE_HIGH, 8, "RO");
            xml += int_reg("GevTimestampValue", STANDARD, TIMESTAMP_VALUE_HIGH, 8, "RO");

            xml += enumeration("DeviceTLType", {{"GigEVision", 1}}, "<Value>1</Value>");
            xml += string_reg("DeviceSerialNumber", SERIAL_NUMBER, SERIAL_NUMBER_SIZE, "RO");
            xml += string_reg("DeviceUserID", USER_DEFINED_NAME, USER_DEFINED_NAME_SIZE, "RW");
            xml += "</RegisterDescription>\n";
            return xml;
        }

        tinyxml2::XMLElement* find(tinyxml2::XMLElement* root, std::string_view name)
        {
            for (auto child = root->FirstChildElement(); child != nullptr; child = child->NextSiblingElement())
            {
                char const* attribute = child->Attribute("Name");
                if (attribute != nullptr and name == attribute)
                {
                    return child;
                }
            }
            return nullptr;
        }

        // Creates the category, listed in Root, when absent.
        void list(tinyxml2::XMLElement* root, std::string_view name, std::span<std::string_view const> features)
        {
            tinyxml2::XMLElement* category = find(root, name);
            if (category == nullptr)
            {
                category = root->InsertNewChildElement("Category");
                category->SetAttribute("Name", std::string{name}.c_str());
                category->SetAttribute("NameSpace", "Standard");
                tinyxml2::XMLElement* top = find(root, "Root");
                assert(top != nullptr);
                top->InsertNewChildElement("pFeature")->SetText(std::string{name}.c_str());
            }
            for (std::string_view feature : features)
            {
                bool listed = false;
                for (auto child = category->FirstChildElement("pFeature"); child != nullptr; child = child->NextSiblingElement("pFeature"))
                {
                    listed = listed or (child->GetText() != nullptr and feature == child->GetText());
                }
                if (not listed)
                {
                    category->InsertNewChildElement("pFeature")->SetText(std::string{feature}.c_str());
                }
            }
        }

        std::string model_of(tinyxml2::XMLElement* root)
        {
            char const* model = root->Attribute("ModelName");
            tinyxml2::XMLElement* node = find(root, "DeviceModelName");
            if (node != nullptr and node->FirstChildElement("Value") != nullptr and node->FirstChildElement("Value")->GetText() != nullptr)
            {
                model = node->FirstChildElement("Value")->GetText();
            }
            std::string sanitised;
            if (model == nullptr)
            {
                return sanitised;
            }
            for (char c : std::string_view{model})
            {
                if ((c >= 'a' and c <= 'z') or (c >= 'A' and c <= 'Z') or (c >= '0' and c <= '9'))
                {
                    sanitised += c;
                }
                else
                {
                    sanitised += '_';
                }
            }
            return sanitised;
        }
    }

    result<ServedXml, std::string> serve_xml(std::string_view source, uint16_t max_packet_size, bool extended_ids_only)
    {
        assert(max_packet_size >= PACKET_SIZE_MIN);
        tinyxml2::XMLDocument document;
        if (document.Parse(source.data(), source.size()) != tinyxml2::XML_SUCCESS)
        {
            return std::unexpected(std::format("source XML: {}", document.ErrorStr()));
        }
        tinyxml2::XMLElement* root = document.RootElement();
        if (root == nullptr or find(root, "Root") == nullptr)
        {
            return std::unexpected("source XML: no Root category");
        }
        std::string const model = model_of(root);

        for (std::string_view name : REPLACED)
        {
            tinyxml2::XMLElement* replaced = find(root, name);
            if (replaced != nullptr)
            {
                root->DeleteChild(replaced);
            }
        }

        tinyxml2::XMLDocument addition;
        [[maybe_unused]] tinyxml2::XMLError const parsed = addition.Parse(added(max_packet_size, extended_ids_only).c_str());
        assert(parsed == tinyxml2::XML_SUCCESS);
        for (auto node = addition.RootElement()->FirstChildElement(); node != nullptr; node = node->NextSiblingElement())
        {
            if (find(root, node->Attribute("Name")) != nullptr)
            {
                return std::unexpected(std::format("{} '{}': already defined by the source", node->Name(), node->Attribute("Name")));
            }
            root->InsertEndChild(node->DeepClone(&document));
        }
        list(root, "TransportLayerControl", TRANSPORT);
        list(root, "DeviceControl", REPLACED);
        root->SetAttribute("StandardNameSpace", "GEV");
        root->SetAttribute("VersionGuid", ZERO_GUID.data());

        tinyxml2::XMLPrinter printer;
        document.Print(&printer);
        std::string xml{printer.CStr(), static_cast<std::size_t>(printer.CStrSize() - 1)};
        uint64_t const hash = fnv1a(xml);
        std::string const guid = std::format("{:08X}-{:04X}-{:04X}-0000-000000000000", hash >> 32, (hash >> 16) & 0xFFFF, hash & 0xFFFF);
        xml.replace(xml.find(VERSION_GUID) + VERSION_GUID.size(), guid.size(), guid);

        std::string url = std::format("Local:kickcam_{}_{:016x}.xml;10000;{:x}", model, hash, xml.size());
        return ServedXml{std::move(xml), std::move(url)};
    }
}
