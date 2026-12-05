#include <cassert>
#include <format>
#include <set>
#include <string_view>
#include <vector>

#include "kickcam/PixelFormat.h"
#include "uvc/Description.h"
#include "uvc/Registers.h"

namespace kickcam::uvc
{
    namespace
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

        bool is_digit(char c)
        {
            return c >= '0' and c <= '9';
        }

        bool is_letter(char c)
        {
            return (c >= 'a' and c <= 'z') or (c >= 'A' and c <= 'Z');
        }

        // "Power Line Frequency" gives "PowerLineFrequency"; the prefix goes before a leading digit.
        std::string identifier(std::string_view label, std::string_view prefix)
        {
            std::string name;
            bool word = true;
            for (char c : label)
            {
                if (not is_letter(c) and not is_digit(c))
                {
                    word = true;
                    continue;
                }
                if (word and c >= 'a' and c <= 'z')
                {
                    c = static_cast<char>(c - 'a' + 'A');
                }
                name += c;
                word = false;
            }
            if (name.empty() or is_digit(name.front()))
            {
                name.insert(0, prefix);
            }
            return name;
        }

        // Appends 2, 3... until the name is new.
        std::string unique(std::string const& name, std::set<std::string>& taken)
        {
            std::string candidate = name;
            for (int n = 2; taken.contains(candidate); ++n)
            {
                candidate = name + std::to_string(n);
            }
            taken.insert(candidate);
            return candidate;
        }

        std::string pixel_format_name(uint32_t value)
        {
            switch (value)
            {
                case pfnc::Mono8:                         { return "Mono8"; }
                case pfnc::Mono16:                        { return "Mono16"; }
                case pfnc::BayerGR8:                      { return "BayerGR8"; }
                case pfnc::BayerRG8:                      { return "BayerRG8"; }
                case pfnc::BayerGB8:                      { return "BayerGB8"; }
                case pfnc::BayerBG8:                      { return "BayerBG8"; }
                case pfnc::BayerGR12:                     { return "BayerGR12"; }
                case pfnc::BayerRG12:                     { return "BayerRG12"; }
                case pfnc::BayerGB12:                     { return "BayerGB12"; }
                case pfnc::BayerBG12:                     { return "BayerBG12"; }
                case pfnc::BayerGR12Packed:               { return "BayerGR12Packed"; }
                case pfnc::BayerRG12Packed:               { return "BayerRG12Packed"; }
                case pfnc::BayerGB12Packed:               { return "BayerGB12Packed"; }
                case pfnc::BayerBG12Packed:               { return "BayerBG12Packed"; }
                case pfnc::RGB8:                          { return "RGB8"; }
                case pfnc::BGR8:                          { return "BGR8"; }
                case pfnc::YUV422_8:                      { return "YUV422_8"; }
                case pfnc::YUV422_8_UYVY:                 { return "YUV422_8_UYVY"; }
                case pfnc::YCbCr420_8_YY_CbCr_Semiplanar: { return "YCbCr420_8_YY_CbCr_Semiplanar"; }
                case pfnc::Coord3D_C16:                   { return "Coord3D_C16"; }
                case pfnc::JPEG:                          { return "JPEG"; }
                default:                                  { return std::format("PixelFormat{:08X}", value); }
            }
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

        struct Entry
        {
            std::string name;
            std::string display_name;
            int64_t value;
        };

        void enumeration(std::string& xml, std::string_view name, std::string_view head, std::vector<Entry> const& entries,
                         std::string_view value)
        {
            xml += std::format("    <Enumeration Name=\"{}\">\n{}", name, head);
            for (Entry const& entry : entries)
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

        std::string sfnc_name(Meaning meaning)
        {
            switch (meaning)
            {
                case Meaning::exposure_time_100us: { return "ExposureTime"; }
                case Meaning::exposure_auto:       { return "ExposureAuto"; }
                case Meaning::gain:                { return "Gain"; }
                case Meaning::gain_auto:           { return "GainAuto"; }
                case Meaning::white_balance_auto:  { return "BalanceWhiteAuto"; }
                case Meaning::gamma_x100:          { return "Gamma"; }
                case Meaning::none:                { break; }
            }
            return {};
        }

        bool has_entry(Control const& control, int64_t index)
        {
            for (MenuEntry const& entry : control.entries)
            {
                if (entry.index == index)
                {
                    return true;
                }
            }
            return false;
        }

        std::vector<Entry> entries_of(Control const& control)
        {
            std::vector<Entry> entries;
            std::set<std::string> taken;
            switch (control.meaning)
            {
                case Meaning::gain_auto:
                case Meaning::white_balance_auto:
                {
                    assert(control.type == ControlType::boolean);
                    entries.push_back({"Off", "", 0});
                    entries.push_back({"Continuous", "", 1});
                    return entries;
                }
                case Meaning::exposure_auto:
                {
                    assert(control.type == ControlType::menu);
                    taken = {"Off", "Continuous"};
                    if (has_entry(control, exposure_mode::MANUAL))
                    {
                        entries.push_back({"Off", "", exposure_mode::MANUAL});
                    }
                    int64_t continuous = exposure_mode::AUTO;
                    if (has_entry(control, exposure_mode::APERTURE_PRIORITY))
                    {
                        continuous = exposure_mode::APERTURE_PRIORITY;
                    }
                    if (has_entry(control, continuous))
                    {
                        entries.push_back({"Continuous", "", continuous});
                    }
                    // The other modes keep the device's labels, so that any value the device holds reads.
                    for (MenuEntry const& entry : control.entries)
                    {
                        if (entry.index != exposure_mode::MANUAL and entry.index != continuous)
                        {
                            entries.push_back({unique(identifier(entry.name, "Value"), taken), entry.name, entry.index});
                        }
                    }
                    return entries;
                }
                default:
                {
                    break;
                }
            }
            for (MenuEntry const& entry : control.entries)
            {
                if (control.type == ControlType::integer_menu)
                {
                    std::string number = std::to_string(entry.value);
                    if (entry.value < 0)
                    {
                        number = "Minus" + std::to_string(0 - static_cast<uint64_t>(entry.value));
                    }
                    entries.push_back({unique("Value" + number, taken), "", entry.index});
                }
                else
                {
                    entries.push_back({unique(identifier(entry.name, "Value"), taken), entry.name, entry.index});
                }
            }
            return entries;
        }

        // Returns false when the XML cannot express the control.
        bool control_nodes(std::string& xml, Control const& control, std::size_t index, std::string const& name)
        {
            std::string const raw = std::format("Uvc_Control{}Reg", index);
            std::string const locked = std::format("Uvc_Control{}Locked", index);
            std::string const head = std::format("        <DisplayName>{}</DisplayName>\n        <pIsLocked>{}</pIsLocked>\n",
                                                  escape(control.name), locked);
            uint64_t const address = address::CONTROL + address::CONTROL_STRIDE * index;

            bool const as_enumeration = control.type == ControlType::boolean and control.meaning != Meaning::none;
            if (control.type == ControlType::menu or control.type == ControlType::integer_menu or as_enumeration)
            {
                std::vector<Entry> const entries = entries_of(control);
                if (entries.empty())
                {
                    return false;
                }
                enumeration(xml, name, head, entries, raw);
            }
            else if (control.type == ControlType::boolean)
            {
                xml += std::format("    <Boolean Name=\"{}\">\n{}        <pValue>{}</pValue>\n    </Boolean>\n", name, head, raw);
            }
            else if (control.type == ControlType::button)
            {
                xml += std::format("    <Command Name=\"{}\">\n{}        <pValue>{}</pValue>\n        <CommandValue>1</CommandValue>\n    </Command>\n",
                                   name, head, raw);
            }
            else
            {
                int64_t step = control.step;
                if (step < 1)
                {
                    step = 1;
                }
                std::string integer = name;
                std::string_view to;
                std::string_view from;
                std::string_view unit;
                switch (control.meaning)
                {
                    case Meaning::exposure_time_100us:
                    {
                        to = "ROUND(FROM / 100)";
                        from = "TO * 100";
                        unit = "us";
                        break;
                    }
                    case Meaning::gain:
                    {
                        to = "ROUND(FROM)";
                        from = "TO";
                        break;
                    }
                    case Meaning::gamma_x100:
                    {
                        to = "ROUND(FROM * 100)";
                        from = "TO / 100";
                        break;
                    }
                    default:
                    {
                        break;
                    }
                }
                std::string integer_head = head;
                if (not to.empty())
                {
                    assert(control.type == ControlType::integer);
                    integer = std::format("Uvc_Control{}", index);
                    integer_head.clear();
                    xml += std::format(R"(    <Converter Name="{}">
{}        <FormulaTo>{}</FormulaTo>
        <FormulaFrom>{}</FormulaFrom>
        <pValue>{}</pValue>
)", name, head, to, from, integer);
                    if (not unit.empty())
                    {
                        xml += std::format("        <Unit>{}</Unit>\n", unit);
                    }
                    xml += "    </Converter>\n";
                }
                xml += std::format(R"(    <Integer Name="{}">
{}        <pValue>{}</pValue>
        <Min>{}</Min>
        <Max>{}</Max>
        <Inc>{}</Inc>
    </Integer>
)", integer, integer_head, raw, control.minimum, control.maximum, step);
            }

            std::string_view access = "RW";
            if (control.read_only)
            {
                access = "RO";
            }
            if (control.write_only or control.type == ControlType::button)
            {
                access = "WO";
            }
            int length = 4;
            if (control.type == ControlType::integer64)
            {
                length = 8;
            }
            int_reg(xml, raw, address, length, access, control.type != ControlType::bitmask);
            int_reg(xml, locked, address + (address::CONTROL_LOCKED - address::CONTROL), 4, "RO", false);
            return true;
        }
    }

    std::string describe(Model const& model)
    {
        std::set<std::string> taken
        {
            "Root", "DeviceControl", "ImageFormatControl", "AcquisitionControl", "AnalogControl", "TransportLayerControl",
            "UvcControl", "Device", "DeviceVendorName", "DeviceModelName", "DeviceVersion", "DeviceSerialNumber",
            "DeviceUserID", "Width", "Height", "WidthMax", "HeightMax", "PixelFormat", "FrameSize", "AcquisitionMode",
            "AcquisitionStart", "AcquisitionStop", "AcquisitionFrameRate", "PayloadSize", "TLParamsLocked",
        };
        // SFNC names first: a control the device happens to call "Gain" must not take the name from the gain.
        std::vector<std::string> names(model.controls.size());
        for (bool sfnc : {true, false})
        {
            for (std::size_t i = 0; i < model.controls.size(); ++i)
            {
                Control const& control = model.controls[i];
                if ((control.meaning != Meaning::none) != sfnc)
                {
                    continue;
                }
                std::string preferred = sfnc_name(control.meaning);
                if (not sfnc)
                {
                    preferred = identifier(control.name, "Uvc");
                }
                names[i] = unique(preferred, taken);
            }
        }

        std::vector<std::string> acquisition{"AcquisitionMode", "AcquisitionStart", "AcquisitionStop", "AcquisitionFrameRate"};
        std::vector<std::string> analog;
        std::vector<std::string> others;
        std::string controls;
        for (std::size_t i = 0; i < model.controls.size(); ++i)
        {
            Control const& control = model.controls[i];
            if (not control_nodes(controls, control, i, names[i]))
            {
                continue;
            }
            switch (control.meaning)
            {
                case Meaning::exposure_time_100us:
                case Meaning::exposure_auto:
                {
                    acquisition.push_back(names[i]);
                    break;
                }
                case Meaning::none:
                {
                    others.push_back(names[i]);
                    break;
                }
                default:
                {
                    analog.push_back(names[i]);
                    break;
                }
            }
        }

        std::string xml = std::format(R"(<?xml version="1.0" encoding="utf-8"?>
<RegisterDescription ModelName="{}" VendorName="{}" StandardNameSpace="None"
    SchemaMajorVersion="1" SchemaMinorVersion="1" SchemaSubMinorVersion="0"
    MajorVersion="1" MinorVersion="0" SubMinorVersion="0"
    ProductGuid="00000000-0000-0000-0000-000000000000" VersionGuid="00000000-0000-0000-0000-000000000000"
    xmlns="http://www.genicam.org/GenApi/Version_1_1">
)", escape(model.info.model), escape(model.info.vendor));

        std::vector<std::string> root{"DeviceControl", "ImageFormatControl", "AcquisitionControl"};
        if (not analog.empty())
        {
            root.push_back("AnalogControl");
        }
        root.push_back("TransportLayerControl");
        if (not others.empty())
        {
            root.push_back("UvcControl");
        }
        category(xml, "Root", root);
        category(xml, "DeviceControl", {"DeviceVendorName", "DeviceModelName", "DeviceVersion", "DeviceSerialNumber", "DeviceUserID"});
        category(xml, "ImageFormatControl", {"Width", "Height", "WidthMax", "HeightMax", "PixelFormat", "FrameSize"});
        category(xml, "AcquisitionControl", acquisition);
        if (not analog.empty())
        {
            category(xml, "AnalogControl", analog);
        }
        category(xml, "TransportLayerControl", {"PayloadSize", "TLParamsLocked"});
        if (not others.empty())
        {
            category(xml, "UvcControl", others);
        }

        xml += "    <Port Name=\"Device\"/>\n";
        string_node(xml, "DeviceVendorName", model.info.vendor);
        string_node(xml, "DeviceModelName", model.info.model);
        string_node(xml, "DeviceVersion", model.info.version);
        string_node(xml, "DeviceSerialNumber", model.info.serial);
        string_node(xml, "DeviceUserID", model.info.user_name);

        std::string_view const locked = "        <pIsLocked>TLParamsLocked</pIsLocked>\n";
        for (std::string_view axis : {"Width", "Height"})
        {
            xml += std::format(R"(    <Integer Name="{0}">
{1}        <pValue>Uvc_{0}Reg</pValue>
        <pMin>Uvc_{0}Min</pMin>
        <pMax>{0}Max</pMax>
        <Inc>1</Inc>
    </Integer>
)", axis, locked);
        }
        int_reg(xml, "Uvc_WidthReg", address::WIDTH, 4, "RW", false);
        int_reg(xml, "Uvc_HeightReg", address::HEIGHT, 4, "RW", false);
        int_reg(xml, "WidthMax", address::WIDTH_MAX, 4, "RO", false);
        int_reg(xml, "HeightMax", address::HEIGHT_MAX, 4, "RO", false);
        int_reg(xml, "Uvc_WidthMin", address::WIDTH_MIN, 4, "RO", false);
        int_reg(xml, "Uvc_HeightMin", address::HEIGHT_MIN, 4, "RO", false);

        std::vector<Entry> formats;
        for (std::size_t index : selectable_formats(model))
        {
            uint32_t const value = model.formats[index].pixel_format;
            formats.push_back({pixel_format_name(value), "", value});
        }
        enumeration(xml, "PixelFormat", locked, formats, "Uvc_PixelFormatReg");
        int_reg(xml, "Uvc_PixelFormatReg", address::PIXEL_FORMAT, 4, "RW", false);

        std::vector<Size> const sizes = frame_sizes(model);
        xml += std::format("    <Enumeration Name=\"FrameSize\">\n{}", locked);
        for (std::size_t k = 0; k < sizes.size(); ++k)
        {
            xml += std::format(R"(        <EnumEntry Name="Size{}x{}">
            <pIsAvailable>Uvc_FrameSize{}Available</pIsAvailable>
            <Value>{}</Value>
        </EnumEntry>
)", sizes[k].width, sizes[k].height, k, (sizes[k].width << 16) | sizes[k].height);
        }
        xml += "        <pValue>Uvc_FrameSizeReg</pValue>\n    </Enumeration>\n";
        int_reg(xml, "Uvc_FrameSizeReg", address::FRAME_SIZE, 4, "RW", false);
        for (std::size_t k = 0; k < sizes.size(); ++k)
        {
            int_reg(xml, std::format("Uvc_FrameSize{}Available", k), address::FRAME_SIZE_AVAILABLE + 4 * k, 4, "RO", false);
        }

        xml += R"(    <Enumeration Name="AcquisitionMode">
        <EnumEntry Name="Continuous">
            <Value>0</Value>
        </EnumEntry>
        <Value>0</Value>
    </Enumeration>
)";
        for (std::string_view command : {"AcquisitionStart", "AcquisitionStop"})
        {
            xml += std::format(R"(    <Command Name="{0}">
        <pValue>Uvc_{0}Reg</pValue>
        <CommandValue>1</CommandValue>
    </Command>
)", command);
        }
        int_reg(xml, "Uvc_AcquisitionStartReg", address::ACQUISITION_START, 4, "WO", false);
        int_reg(xml, "Uvc_AcquisitionStopReg", address::ACQUISITION_STOP, 4, "WO", false);
        xml += std::format(R"(    <Float Name="AcquisitionFrameRate">
{}        <pValue>Uvc_AcquisitionFrameRateReg</pValue>
        <pMin>Uvc_AcquisitionFrameRateMin</pMin>
        <pMax>Uvc_AcquisitionFrameRateMax</pMax>
        <Unit>Hz</Unit>
    </Float>
)", locked);
        float_reg(xml, "Uvc_AcquisitionFrameRateReg", address::FRAME_RATE, "RW");
        float_reg(xml, "Uvc_AcquisitionFrameRateMin", address::FRAME_RATE_MIN, "RO");
        float_reg(xml, "Uvc_AcquisitionFrameRateMax", address::FRAME_RATE_MAX, "RO");

        int_reg(xml, "PayloadSize", address::PAYLOAD_SIZE, 4, "RO", false);
        int_reg(xml, "TLParamsLocked", address::TL_PARAMS_LOCKED, 4, "RO", false);

        xml += controls;
        xml += "</RegisterDescription>\n";
        return xml;
    }
}
