#include <array>
#include <bit>
#include <cassert>
#include <format>

#include "VirtualDevice.h"
#include "XmlWriter.h"
#include "kickcam/bytes.h"

namespace kickcam
{
    namespace
    {
        constexpr uint64_t STRIDE = 16;
        constexpr uint64_t LOCK = 8;
        [[maybe_unused]] constexpr uint64_t END = 0x10000;

        // In Kind order.
        constexpr std::array<std::string_view, 6> NODES{"Integer", "Float", "Boolean", "Enumeration", "Command", "String"};

        bool is_constant(Feature const& feature)
        {
            return feature.kind == Kind::string or not feature.constant.empty();
        }

        int length_of(Feature const& feature)
        {
            if (feature.kind == Kind::floating)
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
    }

    VirtualDevice::VirtualDevice(std::string prefix)
        : prefix_{std::move(prefix)}
    {
    }

    void VirtualDevice::add(Feature feature)
    {
        assert(not contains(feature.name));
        assert((features_.size() + 1) * STRIDE <= END);
        assert(not (feature.stream_locked and feature.locked));
        assert((feature.min.empty() or feature.p_min.empty()) and (feature.max.empty() or feature.p_max.empty())
               and (feature.inc.empty() or feature.p_inc.empty()));
        features_.push_back(std::move(feature));
    }

    std::size_t VirtualDevice::index_of(std::string_view name) const
    {
        std::size_t i = 0;
        while (i < features_.size() and features_[i].name != name)
        {
            ++i;
        }
        return i;
    }

    bool VirtualDevice::contains(std::string_view name) const
    {
        return index_of(name) < features_.size();
    }

    uint64_t VirtualDevice::address(std::string_view name) const
    {
        assert(contains(name));
        return index_of(name) * STRIDE;
    }

    std::string VirtualDevice::xml(std::string_view model, std::string_view vendor, std::vector<std::string> const& categories) const
    {
        std::vector<std::string> root;
        std::string listed;
        for (std::string const& name : categories)
        {
            std::vector<std::string> features;
            for (Feature const& feature : features_)
            {
                if (feature.category == name)
                {
                    features.push_back(feature.name);
                }
            }
            if (not features.empty())
            {
                root.push_back(name);
                category(listed, name, features);
            }
        }

        std::string xml = register_description(model, vendor);
        category(xml, "Root", root);
        xml += listed;
        xml += "    <Port Name=\"Device\"/>\n";
        for (std::size_t i = 0; i < features_.size(); ++i)
        {
            describe(xml, features_[i], i * STRIDE);
        }
        xml += "</RegisterDescription>\n";
        return xml;
    }

    void VirtualDevice::describe(std::string& xml, Feature const& feature, uint64_t address) const
    {
        std::string base = prefix_ + "_" + feature.name;
        if (feature.name.starts_with(prefix_ + "_"))
        {
            base = feature.name;
        }
        std::string const reg = base + "Reg";
        std::string const lock = base + "Locked";
        bool const constant = is_constant(feature);

        std::string head;
        element(head, "DisplayName", escape(feature.display_name));
        if (constant and feature.access == genapi::Access::RO)
        {
            element(head, "ImposedAccessMode", "RO");
        }
        if (feature.stream_locked)
        {
            element(head, "pIsLocked", "TLParamsLocked");
        }
        if (feature.locked)
        {
            element(head, "pIsLocked", lock);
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

        bool const numeric = feature.kind == Kind::integer or feature.kind == Kind::floating;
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
            xml += std::format("    <Converter Name=\"{}\">\n{}", feature.name, head);
            element(xml, "FormulaTo", feature.formula_to);
            element(xml, "FormulaFrom", feature.formula_from);
            element(xml, "pValue", inner);
            xml += tail + "    </Converter>\n";
        }
        else
        {
            std::string_view const kind = NODES[static_cast<std::size_t>(feature.kind)];
            xml += std::format("    <{} Name=\"{}\">\n{}", kind, feature.name, head);
            for (Entry const& entry : feature.entries)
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
            if (feature.kind == Kind::command)
            {
                element(xml, "CommandValue", "1");
            }
            xml += std::format("    </{}>\n", kind);
        }
        if (constant)
        {
            return;
        }

        if (feature.kind == Kind::floating)
        {
            float_reg(xml, name, address, text_of(feature.access));
        }
        else
        {
            int_reg(xml, name, address, length_of(feature), text_of(feature.access), feature.is_signed);
        }
        if (feature.locked)
        {
            int_reg(xml, lock, address + LOCK, 4, "RO", false);
        }
    }

    Feature const* VirtualDevice::at(uint64_t address, std::size_t size) const
    {
        std::size_t const index = address / STRIDE;
        if (index >= features_.size())
        {
            return nullptr;
        }
        Feature const& feature = features_[index];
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

    result<bool> VirtualDevice::is_locked(Feature const& feature) const
    {
        if (feature.locked)
        {
            return feature.locked();
        }
        if (not feature.stream_locked)
        {
            return false;
        }
        std::size_t const tl = index_of("TLParamsLocked");
        assert(tl < features_.size());
        return features_[tl].get().transform([](int64_t locked) { return locked != 0; });
    }

    result<void> VirtualDevice::read(uint64_t address, std::span<uint8_t> data)
    {
        Feature const* feature = at(address, data.size());
        if (feature == nullptr)
        {
            return make_unexpected(Errc::invalid_address);
        }
        result<uint64_t> value = make_unexpected(Errc::not_readable);
        if (address % STRIDE == LOCK)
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

    result<void> VirtualDevice::write(uint64_t address, std::span<uint8_t const> data)
    {
        Feature const* feature = at(address, data.size());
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
        if (data.size() == 4 and feature->is_signed)
        {
            value = static_cast<int32_t>(static_cast<uint32_t>(raw));
        }
        return feature->set(value);
    }
}
