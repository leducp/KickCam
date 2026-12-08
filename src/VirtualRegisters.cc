#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <format>

#include "RegisterHelpers.h"
#include "Text.h"
#include "kickcam/VirtualRegisters.h"
#include "kickcam/bytes.h"

namespace kickcam
{
    namespace
    {
        constexpr uint64_t BASE = 0x1000'0000;
        constexpr uint64_t STRIDE = 16;
        constexpr uint64_t LOCK = 8;
        static_assert(BASE % STRIDE == 0 and BASE + VIRTUAL_FEATURES_MAX * STRIDE <= 0x1'0000'0000);

        // In FeatureKind order.
        constexpr std::array<std::string_view, 6> NODES{"Integer", "Float", "Boolean", "Enumeration", "Command", "String"};
        // In FeatureVisibility order.
        constexpr std::array<std::string_view, 3> VISIBILITIES{"", "Expert", "Invisible"};
        constexpr std::string_view STANDARD = " NameSpace=\"Standard\"";

        bool is_constant(VirtualFeature const& feature)
        {
            return feature.kind == FeatureKind::string or not feature.constant.empty();
        }

        int length_of(VirtualFeature const& feature)
        {
            if (feature.kind == FeatureKind::floating)
            {
                return 8;
            }
            return feature.length;
        }

        std::string_view text_of(genapi::Access access)
        {
            switch (access)
            {
                case genapi::Access::RO: { return "RO"; }
                case genapi::Access::WO: { return "WO"; }
                default:                 { return "RW"; }
            }
        }

        void element(std::string& xml, std::string_view tag, std::string_view value)
        {
            if (not value.empty())
            {
                xml += std::format("        <{0}>{1}</{0}>\n", tag, value);
            }
        }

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

        constexpr std::string_view LITTLE_ENDIANESS = "        <Endianess>LittleEndian</Endianess>\n";

        std::string int_reg(std::string_view name, std::string_view space, uint64_t address, int length, std::string_view access, bool is_signed)
        {
            std::string_view sign = "Unsigned";
            if (is_signed)
            {
                sign = "Signed";
            }
            return register_xml("IntReg", name, space, address, length, access, std::format("        <Sign>{}</Sign>\n{}", sign, LITTLE_ENDIANESS));
        }

        void category(std::string& xml, std::string_view name, std::string_view space, std::vector<std::string> const& features)
        {
            xml += std::format("    <Category Name=\"{}\"{}>\n", name, space);
            for (std::string const& feature : features)
            {
                xml += std::format("        <pFeature>{}</pFeature>\n", feature);
            }
            xml += "    </Category>\n";
        }
    }

    VirtualRegisters::VirtualRegisters(std::string prefix)
        : prefix_{std::move(prefix)}
    {
        constexpr genapi::Access RO = genapi::Access::RO;
        for (auto const& [name, version] : {std::pair{"DeviceSFNCVersionMajor", "2"}, {"DeviceSFNCVersionMinor", "8"},
                                            {"DeviceSFNCVersionSubMinor", "0"}})
        {
            add({.name = name, .kind = FeatureKind::integer, .category = "DeviceControl", .access = RO, .constant = version});
        }
        add({.name = "DeviceTLType", .kind = FeatureKind::enumeration, .category = "DeviceControl", .access = RO, .entries = {{"Custom", 0}},
             .constant = "0"});
        add({.name = "DeviceScanType", .kind = FeatureKind::enumeration, .category = "DeviceControl", .access = RO,
             .visibility = FeatureVisibility::expert, .entries = {{"Areascan", 0}, {"Areascan3D", 1}},
             .get = [this]
             {
                 return int64_t{std::ranges::any_of(features_, [](VirtualFeature const& feature) { return feature.category == "Scan3dControl"; })};
             }});
    }

    void VirtualRegisters::add(VirtualFeature feature)
    {
        assert(not contains(feature.name));
        assert(features_.size() < VIRTUAL_FEATURES_MAX);
        assert(not (feature.stream_locked and feature.locked));
        assert(feature.access == genapi::Access::RO or feature.access == genapi::Access::WO or feature.access == genapi::Access::RW);
        assert(feature.length == 1 or feature.length == 2 or feature.length == 4 or feature.length == 8);
        assert((feature.min.empty() or feature.p_min.empty()) and (feature.max.empty() or feature.p_max.empty())
               and (feature.inc.empty() or feature.p_inc.empty()));
        features_.push_back(std::move(feature));
    }

    void VirtualRegisters::add_params_lock(std::function<bool()> acquiring)
    {
        acquiring_ = std::move(acquiring);
        add({.name = "TLParamsLocked", .kind = FeatureKind::integer, .category = "TransportLayerControl", .visibility = FeatureVisibility::invisible,
             .get = [this] { return int64_t{params_locked()}; },
             .set = [this](int64_t locked) -> result<void>
             {
                 host_locked_ = locked != 0;
                 return {};
             }});
    }

    bool VirtualRegisters::params_locked() const
    {
        assert(acquiring_);
        return host_locked_ or acquiring_();
    }

    void VirtualRegisters::add_acquisition()
    {
        add({.name = "AcquisitionStart", .kind = FeatureKind::command, .category = "AcquisitionControl", .access = genapi::Access::WO,
             .set = [this](int64_t) -> result<void>
             {
                 if (acquisition_ == nullptr)
                 {
                     return make_unexpected(Errc::not_available);
                 }
                 if (acquisition_->acquiring() and not starting_)
                 {
                     return {};
                 }
                 auto started = acquisition_->start();
                 starting_ = not started and started.error() == Errc::busy;
                 return started;
             }});
        add({.name = "AcquisitionStop", .kind = FeatureKind::command, .category = "AcquisitionControl", .access = genapi::Access::WO,
             .set = [this](int64_t) -> result<void>
             {
                 starting_ = false;
                 if (acquisition_ == nullptr)
                 {
                     return {};
                 }
                 return acquisition_->stop();
             }});
    }

    steady_clock::time_point VirtualRegisters::Acquisition::ready_at() const
    {
        return steady_clock::time_point::min();
    }

    void VirtualRegisters::attach(Acquisition* acquisition)
    {
        acquisition_ = acquisition;
        starting_ = false;
    }

    VirtualRegisters::Acquisition* VirtualRegisters::acquisition() const
    {
        return acquisition_;
    }

    bool VirtualRegisters::acquiring() const
    {
        return acquisition_ != nullptr and acquisition_->acquiring();
    }

    steady_clock::time_point VirtualRegisters::ready_at() const
    {
        if (acquisition_ == nullptr)
        {
            return steady_clock::time_point::min();
        }
        return acquisition_->ready_at();
    }

    std::size_t VirtualRegisters::index_of(std::string_view name) const
    {
        std::size_t i = 0;
        while (i < features_.size() and features_[i].name != name)
        {
            ++i;
        }
        return i;
    }

    bool VirtualRegisters::contains(std::string_view name) const
    {
        return index_of(name) < features_.size();
    }

    uint64_t VirtualRegisters::address(std::string_view name) const
    {
        assert(contains(name));
        return BASE + index_of(name) * STRIDE;
    }

    std::string VirtualRegisters::xml(std::string_view model, std::string_view vendor, std::vector<std::string> const& categories) const
    {
        assert(std::ranges::all_of(features_, [&](VirtualFeature const& feature)
        {
            return feature.category.empty() or std::ranges::contains(categories, feature.category);
        }));
        std::vector<std::string> root;
        std::string listed;
        for (std::string const& name : categories)
        {
            std::vector<std::string> features;
            std::string_view space;
            for (VirtualFeature const& feature : features_)
            {
                if (feature.category == name)
                {
                    features.push_back(feature.name);
                    if (not feature.custom)
                    {
                        space = STANDARD;
                    }
                }
            }
            if (not features.empty())
            {
                root.push_back(name);
                category(listed, name, space, features);
            }
        }

        std::string xml = std::format(R"(<?xml version="1.0" encoding="utf-8"?>
<RegisterDescription ModelName="{}" VendorName="{}" StandardNameSpace="None"
    SchemaMajorVersion="1" SchemaMinorVersion="1" SchemaSubMinorVersion="0"
    MajorVersion="1" MinorVersion="0" SubMinorVersion="0"
    ProductGuid="00000000-0000-0000-0000-000000000000" VersionGuid="00000000-0000-0000-0000-000000000000"
    xmlns="http://www.genicam.org/GenApi/Version_1_1">
)", identifier(model, "Model"), identifier(vendor, "Vendor"));
        category(xml, "Root", STANDARD, root);
        xml += listed;
        xml += std::format("    <Port Name=\"Device\"{}/>\n", STANDARD);
        for (std::size_t i = 0; i < features_.size(); ++i)
        {
            describe(xml, features_[i], BASE + i * STRIDE);
        }
        xml += "</RegisterDescription>\n";
        return xml;
    }

    void VirtualRegisters::describe(std::string& xml, VirtualFeature const& feature, uint64_t address) const
    {
        std::string base = prefix_ + "_" + feature.name;
        if (feature.name.starts_with(prefix_ + "_"))
        {
            base = feature.name;
        }
        std::string const reg = base + "Reg";
        std::string const lock = base + "Locked";
        bool const constant = is_constant(feature);

        std::string_view space;
        if (not feature.custom and not feature.category.empty())
        {
            space = STANDARD;
        }

        std::string head;
        element(head, "Description", escape(feature.description));
        element(head, "DisplayName", escape(feature.display_name));
        element(head, "Visibility", VISIBILITIES[static_cast<std::size_t>(feature.visibility)]);
        if (feature.stream_locked)
        {
            element(head, "pIsLocked", "TLParamsLocked");
        }
        if (feature.locked)
        {
            element(head, "pIsLocked", lock);
        }
        if (constant and feature.access == genapi::Access::RO)
        {
            element(head, "ImposedAccessMode", "RO");
        }

        std::string bounds;
        element(bounds, "Min", feature.min);
        element(bounds, "pMin", feature.p_min);
        element(bounds, "Max", feature.max);
        element(bounds, "pMax", feature.p_max);
        element(bounds, "Inc", feature.inc);
        element(bounds, "pInc", feature.p_inc);

        std::string tail;
        element(tail, "Unit", feature.unit);
        for (std::string const& selected : feature.selected)
        {
            element(tail, "pSelected", selected);
        }

        bool const numeric = feature.kind == FeatureKind::integer or feature.kind == FeatureKind::floating;
        std::string name = reg;
        if (numeric and head.empty() and bounds.empty() and tail.empty() and feature.formula_to.empty() and not constant)
        {
            name = feature.name;
        }
        else if (not feature.formula_to.empty())
        {
            std::string inner = reg;
            if (not bounds.empty())
            {
                inner = base;
                xml += std::format("    <Integer Name=\"{}\">\n        <pValue>{}</pValue>\n{}    </Integer>\n", inner, reg, bounds);
            }
            xml += std::format("    <Converter Name=\"{}\"{}>\n{}", feature.name, space, head);
            element(xml, "FormulaTo", feature.formula_to);
            element(xml, "FormulaFrom", feature.formula_from);
            element(xml, "pValue", inner);
            xml += tail + "    </Converter>\n";
        }
        else
        {
            std::string_view const kind = NODES[static_cast<std::size_t>(feature.kind)];
            xml += std::format("    <{} Name=\"{}\"{}>\n{}", kind, feature.name, space, head);
            for (FeatureEntry const& entry : feature.entries)
            {
                xml += std::format("        <EnumEntry Name=\"{}\">\n", entry.name);
                if (not entry.display_name.empty())
                {
                    xml += std::format("            <DisplayName>{}</DisplayName>\n", escape(entry.display_name));
                }
                if (not entry.available.empty())
                {
                    xml += std::format("            <pIsAvailable>{}</pIsAvailable>\n", entry.available);
                }
                xml += std::format("            <Value>{}</Value>\n        </EnumEntry>\n", entry.value);
            }
            if (constant)
            {
                xml += std::format("        <Value>{}</Value>\n", escape(feature.constant));
            }
            else
            {
                element(xml, "pValue", reg);
            }
            xml += bounds + tail;
            if (feature.kind == FeatureKind::command)
            {
                element(xml, "CommandValue", "1");
            }
            xml += std::format("    </{}>\n", kind);
        }
        if (constant)
        {
            return;
        }

        if (name != feature.name)
        {
            space = {};
        }
        if (feature.kind == FeatureKind::floating)
        {
            xml += register_xml("FloatReg", name, space, address, 8, text_of(feature.access), LITTLE_ENDIANESS);
        }
        else
        {
            xml += int_reg(name, space, address, length_of(feature), text_of(feature.access), feature.is_signed);
        }
        if (feature.locked)
        {
            xml += int_reg(lock, "", address + LOCK, 4, "RO", false);
        }
    }

    VirtualFeature const* VirtualRegisters::at(uint64_t address, std::size_t size) const
    {
        if (address < BASE)
        {
            return nullptr;
        }
        std::size_t const index = (address - BASE) / STRIDE;
        if (index >= features_.size())
        {
            return nullptr;
        }
        VirtualFeature const& feature = features_[index];
        uint64_t const offset = address % STRIDE;
        if (offset == LOCK and feature.locked and size == 4)
        {
            return &feature;
        }
        if (offset == 0 and not is_constant(feature) and size == static_cast<std::size_t>(length_of(feature)))
        {
            return &feature;
        }
        return nullptr;
    }

    result<bool> VirtualRegisters::is_locked(VirtualFeature const& feature) const
    {
        if (feature.locked)
        {
            return feature.locked();
        }
        return feature.stream_locked and params_locked();
    }

    result<void> VirtualRegisters::read(uint64_t address, std::span<uint8_t> data)
    {
        VirtualFeature const* feature = at(address, data.size());
        if (feature == nullptr)
        {
            return make_unexpected(Errc::invalid_address);
        }
        bool const lock = address % STRIDE == LOCK;
        if (not lock and feature->access == genapi::Access::WO)
        {
            return make_unexpected(Errc::not_readable);
        }
        result<uint64_t> value = make_unexpected(Errc::not_readable);
        if (lock)
        {
            value = feature->locked().transform([](bool locked) { return uint64_t{locked}; });
        }
        else if (feature->get_float)
        {
            value = feature->get_float().transform([](double number) { return std::bit_cast<uint64_t>(number); });
        }
        else if (feature->get)
        {
            value = feature->get().transform([](int64_t number) { return static_cast<uint64_t>(number); });
        }
        if (not value)
        {
            return std::unexpected(value.error());
        }
        store<std::endian::little>(data, *value);
        return {};
    }

    result<void> VirtualRegisters::write(uint64_t address, std::span<uint8_t const> data)
    {
        VirtualFeature const* feature = at(address, data.size());
        if (feature == nullptr)
        {
            return make_unexpected(Errc::invalid_address);
        }
        if (address % STRIDE == LOCK or feature->access == genapi::Access::RO)
        {
            return make_unexpected(Errc::not_writable);
        }
        auto locked = is_locked(*feature);
        if (not locked)
        {
            return std::unexpected(locked.error());
        }
        if (*locked)
        {
            return make_unexpected(Errc::locked);
        }
        uint64_t const raw = load<std::endian::little>(data);
        if (feature->set_float)
        {
            return feature->set_float(std::bit_cast<double>(raw));
        }
        if (not feature->set)
        {
            return make_unexpected(Errc::not_writable);
        }
        int64_t value = static_cast<int64_t>(raw);
        if (feature->is_signed and data.size() < sizeof(uint64_t))
        {
            uint64_t const sign = uint64_t{1} << (data.size() * 8 - 1);
            value = static_cast<int64_t>((raw ^ sign) - sign);
        }
        return feature->set(value);
    }
}
