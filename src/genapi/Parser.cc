#include <algorithm>
#include <array>
#include <charconv>
#include <concepts>
#include <functional>
#include <initializer_list>
#include <optional>
#include <span>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include <tinyxml2.h>

#include "kickcam/Error.h"
#include "kickcam/genapi/NodeMap.h"
#include "genapi/Number.h"
#include "genapi/RegisterNodes.h"
#include "genapi/SwissKnifeNodes.h"

namespace kickcam::genapi
{
    namespace
    {
        // Elements that change nothing without caching, polling, events or a user interface.
        constexpr std::array<std::string_view, 27> IGNORED
        {
            "Extension", "ToolTip", "Description", "DisplayName", "Visibility", "DocuURL", "IsDeprecated",
            "EventID", "pBlockPolling", "pError", "pAlias", "pCastAlias", "pInvalidator", "pSelected",
            "Streamable", "Unit", "Representation", "DisplayNotation", "DisplayPrecision", "Cachable",
            "PollingTime", "ValidValueSet", "IsSelfClearing", "NumericValue", "Symbolic", "CacheChunkData", "IsLinear",
        };

        // A StructReg has a Comment instead of a Name.
        std::string_view name_of(tinyxml2::XMLElement const* element)
        {
            char const* name = element->Attribute("Name");
            if (name == nullptr)
            {
                name = element->Attribute("Comment");
            }
            if (name == nullptr)
            {
                return {};
            }
            return name;
        }

        std::string fail(tinyxml2::XMLElement const* element, std::string_view problem)
        {
            std::string message{element->Name()};
            message += " '";
            message += name_of(element);
            message += "': ";
            message += problem;
            return message;
        }

        std::string_view raw(tinyxml2::XMLElement const* child)
        {
            char const* value = child->GetText();
            if (value == nullptr)
            {
                return {};
            }
            return value;
        }

        // raw() returns only the first text node: a comment, CDATA section or element would cut the rest off.
        bool split_text(tinyxml2::XMLElement const* child)
        {
            int texts = 0;
            for (auto node = child->FirstChild(); node != nullptr; node = node->NextSibling())
            {
                if (node->ToText() != nullptr)
                {
                    ++texts;
                }
            }
            return texts > 1;
        }

        std::string_view text(tinyxml2::XMLElement const* child)
        {
            std::string_view value = raw(child);
            std::size_t const first = value.find_first_not_of(" \t\r\n");
            if (first == std::string_view::npos)
            {
                return {};
            }
            std::size_t const last = value.find_last_not_of(" \t\r\n");
            return value.substr(first, last - first + 1);
        }

        std::string invalid(tinyxml2::XMLElement const* child, std::string_view what)
        {
            std::string problem = "invalid ";
            problem += what;
            problem += " '";
            problem += text(child);
            problem += "' in <";
            problem += child->Name();
            problem += ">";
            return fail(child->Parent()->ToElement(), problem);
        }

        // Hex_t: hex digits without a 0x prefix.
        result<uint64_t, std::string> hex(tinyxml2::XMLElement const* child)
        {
            std::string_view const value = text(child);
            uint64_t number = 0;
            auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), number, 16);
            if (error != std::errc{} or end != value.data() + value.size())
            {
                return std::unexpected(invalid(child, "hex"));
            }
            return number;
        }

        result<int64_t, std::string> integer(tinyxml2::XMLElement const* child)
        {
            auto number = to_int(text(child));
            if (not number)
            {
                return std::unexpected(invalid(child, "integer"));
            }
            return *number;
        }

        result<int64_t, std::string> index_key(tinyxml2::XMLElement const* child)
        {
            char const* index = child->Attribute("Index");
            if (index == nullptr)
            {
                return std::unexpected(fail(child->Parent()->ToElement(), "no Index in <" + std::string{child->Name()} + ">"));
            }
            auto key = to_int(index);
            if (not key)
            {
                return std::unexpected(fail(child->Parent()->ToElement(), "invalid Index '" + std::string{index} + "' in <" + child->Name() + ">"));
            }
            return *key;
        }

        result<double, std::string> real(tinyxml2::XMLElement const* child)
        {
            auto number = to_double(text(child));
            if (not number)
            {
                return std::unexpected(invalid(child, "float"));
            }
            return *number;
        }

        template<typename T>
        result<T, std::string> number(tinyxml2::XMLElement const* child)
        {
            if constexpr (std::is_integral_v<T>)
            {
                return integer(child);
            }
            else
            {
                return real(child);
            }
        }

        result<bool, std::string> boolean(tinyxml2::XMLElement const* child)
        {
            std::string_view const value = text(child);
            if (value == "true" or value == "1")
            {
                return true;
            }
            if (value == "false" or value == "0")
            {
                return false;
            }
            return std::unexpected(invalid(child, "boolean"));
        }

        result<bool, std::string> choice(tinyxml2::XMLElement const* child, std::string_view first, std::string_view second)
        {
            std::string_view const value = text(child);
            if (value == first)
            {
                return true;
            }
            if (value == second)
            {
                return false;
            }
            return std::unexpected(invalid(child, "value"));
        }

        result<Access, std::string> access(tinyxml2::XMLElement const* child)
        {
            std::string_view const value = text(child);
            if (value == "RO")
            {
                return Access::RO;
            }
            if (value == "WO")
            {
                return Access::WO;
            }
            if (value == "RW")
            {
                return Access::RW;
            }
            return std::unexpected(invalid(child, "access mode"));
        }

        template<typename T, typename U>
        result<bool, std::string> store(T& out, result<U, std::string> value)
        {
            if (not value)
            {
                return std::unexpected(value.error());
            }
            out = *value;
            return true;
        }

        result<void, std::string> check_register(RegisterAccess const& reg, tinyxml2::XMLElement const* element)
        {
            if (reg.port == nullptr)
            {
                return std::unexpected(fail(element, "no <pPort>"));
            }
            auto const* length = std::get_if<int64_t>(&reg.length.source);
            if (length != nullptr and *length <= 0)
            {
                return std::unexpected(fail(element, "no <Length>"));
            }
            return {};
        }

        result<void, std::string> check_int_register(RegisterAccess const& reg, tinyxml2::XMLElement const* element)
        {
            auto valid = check_register(reg, element);
            if (not valid)
            {
                return valid;
            }
            if (std::get<int64_t>(reg.length.source) > 8)
            {
                return std::unexpected(fail(element, "length above 8 bytes"));
            }
            return {};
        }

        class Parser
        {
        public:
            Parser(Port& port, NodeMap& map, Evaluation& evaluation)
                : port_{port}
                , map_{map}
                , evaluation_{evaluation}
            {
            }

            result<SchemaVersion, std::string> parse(std::string_view xml)
            {
                tinyxml2::XMLDocument document;
                if (document.Parse(xml.data(), xml.size()) != tinyxml2::XML_SUCCESS)
                {
                    return std::unexpected("XML: " + std::string{document.ErrorStr()});
                }
                tinyxml2::XMLElement const* const root = document.RootElement();
                if (root == nullptr)
                {
                    return std::unexpected("XML: no root element");
                }
                if (std::string_view{root->Name()} != "RegisterDescription")
                {
                    return std::unexpected("XML: root element is <" + std::string{root->Name()} + ">, not <RegisterDescription>");
                }
                SchemaVersion version{};
                if (root->QueryIntAttribute("SchemaMajorVersion", &version.major) != tinyxml2::XML_SUCCESS
                    or root->QueryIntAttribute("SchemaMinorVersion", &version.minor) != tinyxml2::XML_SUCCESS
                    or root->QueryIntAttribute("SchemaSubMinorVersion", &version.subminor) != tinyxml2::XML_SUCCESS)
                {
                    return std::unexpected("XML: <RegisterDescription> lacks its SchemaMajorVersion, SchemaMinorVersion or SchemaSubMinorVersion");
                }
                auto created = create(root);
                if (not created)
                {
                    return std::unexpected(created.error());
                }
                for (auto const& step : pending_)
                {
                    auto configured = step();
                    if (not configured)
                    {
                        return std::unexpected(configured.error());
                    }
                }
                auto checked = check_references();
                if (not checked)
                {
                    return std::unexpected(checked.error());
                }
                return version;
            }

        private:

            template<typename T>
            std::unique_ptr<T> make(std::string name, tinyxml2::XMLElement const* element)
            {
                auto node = std::make_unique<T>(std::move(name), evaluation_);
                if constexpr (std::derived_from<T, Integer> or std::derived_from<T, Float>)
                {
                    tinyxml2::XMLElement const* unit = element->FirstChildElement("Unit");
                    if (unit != nullptr)
                    {
                        node->unit_text = text(unit);
                    }
                }
                order_.emplace_back(node.get(), element);
                pending_.push_back([this, typed = node.get(), element]
                {
                    current_ = typed;
                    return configure(*typed, element);
                });
                return node;
            }

            // Build all nodes first so references can name nodes defined later.
            result<void, std::string> create(tinyxml2::XMLElement const* parent)
            {
                for (auto element = parent->FirstChildElement(); element != nullptr; element = element->NextSiblingElement())
                {
                    std::string_view const tag = element->Name();
                    if (tag == "Group")
                    {
                        auto created = create(element);
                        if (not created)
                        {
                            return created;
                        }
                        continue;
                    }

                    auto created = create_node(element);
                    if (not created)
                    {
                        return created;
                    }
                    created = create_knives(element);
                    if (not created)
                    {
                        return created;
                    }
                }
                return {};
            }

            // An IntSwissKnife inside a register or a StructEntry adds to its address.
            result<void, std::string> create_knives(tinyxml2::XMLElement const* element)
            {
                for (auto child = element->FirstChildElement("IntSwissKnife"); child != nullptr; child = child->NextSiblingElement("IntSwissKnife"))
                {
                    auto knife = new_name(child);
                    if (not knife)
                    {
                        return std::unexpected(knife.error());
                    }
                    map_.add(make<SwissKnifeNode<int64_t>>(std::move(*knife), child));
                }
                return {};
            }

            result<void, std::string> create_node(tinyxml2::XMLElement const* element)
            {
                std::string_view const tag = element->Name();
                // Each StructEntry becomes a MaskedIntReg. The StructReg itself creates no node.
                if (tag == "StructReg")
                {
                    for (auto entry = element->FirstChildElement("StructEntry"); entry != nullptr; entry = entry->NextSiblingElement("StructEntry"))
                    {
                        auto name = new_name(entry);
                        if (not name)
                        {
                            return std::unexpected(name.error());
                        }
                        map_.add(make<MaskedIntRegNode>(std::move(*name), entry));
                        auto created = create_knives(entry);
                        if (not created)
                        {
                            return created;
                        }
                    }
                    return {};
                }

                auto checked = new_name(element);
                if (not checked)
                {
                    return std::unexpected(checked.error());
                }
                std::string name = std::move(*checked);

                if (tag == "Node")              { map_.add(make<NodeBase<Node>>(std::move(name), element)); }
                else if (tag == "Category")     { map_.add(make<CategoryNode>(std::move(name), element)); }
                else if (tag == "Integer")      { map_.add(make<ValueNode<int64_t>>(std::move(name), element)); }
                else if (tag == "IntReg")       { map_.add(make<MaskedIntRegNode>(std::move(name), element)); }
                else if (tag == "MaskedIntReg") { map_.add(make<MaskedIntRegNode>(std::move(name), element)); }
                else if (tag == "Float")        { map_.add(make<ValueNode<double>>(std::move(name), element)); }
                else if (tag == "FloatReg")     { map_.add(make<FloatRegNode>(std::move(name), element)); }
                else if (tag == "Boolean")      { map_.add(make<BooleanNode>(std::move(name), element)); }
                else if (tag == "Command")      { map_.add(make<CommandNode>(std::move(name), element)); }
                else if (tag == "String")       { map_.add(make<StringNode>(std::move(name), element)); }
                else if (tag == "StringReg")    { map_.add(make<StringRegNode>(std::move(name), element)); }
                else if (tag == "Register")     { map_.add(make<RegisterNode>(std::move(name), element)); }
                else if (tag == "SwissKnife")    { map_.add(make<SwissKnifeNode<double>>(std::move(name), element)); }
                else if (tag == "IntSwissKnife") { map_.add(make<SwissKnifeNode<int64_t>>(std::move(name), element)); }
                else if (tag == "Converter")     { map_.add(make<ConverterNode<double>>(std::move(name), element)); }
                else if (tag == "IntConverter")  { map_.add(make<ConverterNode<int64_t>>(std::move(name), element)); }
                else if (tag == "Port")
                {
                    PortNode& port = map_.add(make<PortNode>(std::move(name), element));
                    ports_.emplace(port.name(), &port);
                }
                else if (tag == "Enumeration")
                {
                    EnumerationNode& enumeration = map_.add(make<EnumerationNode>(std::move(name), element));
                    auto created = create_entries(enumeration, element);
                    if (not created)
                    {
                        return created;
                    }
                }
                else
                {
                    return std::unexpected(fail(element, "unsupported node type"));
                }
                return {};
            }

            result<std::string, std::string> new_name(tinyxml2::XMLElement const* element) const
            {
                std::string name{name_of(element)};
                if (name.empty())
                {
                    return std::unexpected(fail(element, "no Name attribute"));
                }
                if (map_.get(name) != nullptr)
                {
                    return std::unexpected(fail(element, "duplicate name"));
                }
                return name;
            }

            result<void, std::string> create_entries(EnumerationNode& enumeration, tinyxml2::XMLElement const* element)
            {
                for (auto child = element->FirstChildElement("EnumEntry"); child != nullptr; child = child->NextSiblingElement("EnumEntry"))
                {
                    std::string name{name_of(child)};
                    if (name.empty())
                    {
                        return std::unexpected(fail(child, "no Name attribute"));
                    }
                    enumeration.entry_nodes.push_back(make<EnumEntryNode>(std::move(name), child));
                }
                return {};
            }

            template<typename Handler>
            result<void, std::string> each(Conditions& conditions, tinyxml2::XMLElement const* element, Handler handler)
            {
                for (auto child = element->FirstChildElement(); child != nullptr; child = child->NextSiblingElement())
                {
                    std::string_view const tag = child->Name();
                    if (split_text(child))
                    {
                        return std::unexpected(fail(element, "split text in <" + std::string{tag} + ">"));
                    }
                    result<bool, std::string> handled = handler(child, tag);
                    if (handled and not *handled)
                    {
                        handled = common(conditions, child);
                    }
                    if (not handled)
                    {
                        return std::unexpected(handled.error());
                    }
                    if (not *handled)
                    {
                        return std::unexpected(fail(element, "unsupported element <" + std::string{tag} + ">"));
                    }
                }
                return {};
            }

            result<bool, std::string> common(Conditions& conditions, tinyxml2::XMLElement const* child)
            {
                std::string_view const tag = child->Name();
                if (tag == "pIsImplemented")    { return store(conditions.is_implemented, value_of<int64_t>(child)); }
                if (tag == "pIsAvailable")      { return store(conditions.is_available, value_of<int64_t>(child)); }
                if (tag == "pIsLocked")         { return store(conditions.is_locked, value_of<int64_t>(child)); }
                if (tag == "ImposedAccessMode") { return store(conditions.imposed, access(child)); }
                return std::ranges::find(IGNORED, tag) != IGNORED.end();
            }

            result<bool, std::string> register_element(RegisterAccess& reg, tinyxml2::XMLElement const* child)
            {
                std::string_view const tag = child->Name();
                if (tag == "Address")       { return store(reg.offsets.emplace_back().source, integer(child)); }
                if (tag == "IntSwissKnife")
                {
                    Integer* knife = map_.get<Integer>(name_of(child));
                    references_[current_].push_back(knife);
                    reg.offsets.emplace_back(knife);
                    return true;
                }
                if (tag == "pIndex")
                {
                    RegisterAccess::Index& term = reg.indexes.emplace_back();
                    auto index = store(term.index, value_of<int64_t>(child));
                    if (not index)
                    {
                        return index;
                    }
                    char const* offset = child->Attribute("Offset");
                    if (offset != nullptr)
                    {
                        auto value = to_int(offset);
                        if (not value)
                        {
                            return std::unexpected(fail(child->Parent()->ToElement(), "invalid Offset '" + std::string{offset} + "' in <pIndex>"));
                        }
                        term.offset = IntValue{*value};
                    }
                    char const* p_offset = child->Attribute("pOffset");
                    if (p_offset != nullptr)
                    {
                        Integer* node = map_.get<Integer>(p_offset);
                        if (node == nullptr)
                        {
                            return std::unexpected(fail(child->Parent()->ToElement(), "unknown integer '" + std::string{p_offset} + "' in pOffset"));
                        }
                        references_[current_].push_back(node);
                        term.offset = IntValue{node};
                    }
                    return true;
                }
                if (tag == "pAddress")   { return store(reg.offsets.emplace_back(), value_of<int64_t>(child)); }
                if (tag == "Length")     { return store(reg.length.source, integer(child)); }
                if (tag == "pLength")    { return store(reg.length, value_of<int64_t>(child)); }
                if (tag == "AccessMode") { return store(reg.mode, access(child)); }
                if (tag == "Endianess")  { return store(reg.big_endian, choice(child, "BigEndian", "LittleEndian")); }
                if (tag == "pPort")
                {
                    auto port = ports_.find(text(child));
                    if (port == ports_.end())
                    {
                        return std::unexpected(not_found(child, "a port"));
                    }
                    reg.port = port->second;
                    references_[current_].push_back(reg.port);
                    return true;
                }
                return false;
            }

            // "unknown node" when the name is not in the map, "is not <kind>" when the node has another type.
            std::string not_found(tinyxml2::XMLElement const* child, std::string_view kind) const
            {
                std::string const name{text(child)};
                std::string const tag{child->Name()};
                if (map_.get(name) == nullptr)
                {
                    return fail(child->Parent()->ToElement(), "unknown node '" + name + "' in <" + tag + ">");
                }
                return fail(child->Parent()->ToElement(), "<" + tag + "> '" + name + "' is not " + std::string{kind});
            }

            template<typename Kind, typename T>
            bool refer(std::string_view name, Value<T>& value)
            {
                Kind* node = map_.get<Kind>(name);
                if (node == nullptr)
                {
                    return false;
                }
                references_[current_].push_back(node);
                value.source = node;
                return true;
            }

            // Only an integer value or a formula variable reads a boolean.
            template<typename T>
            result<Value<T>, std::string> value_of(tinyxml2::XMLElement const* child, bool boolean = std::is_integral_v<T>)
            {
                std::string_view const name = text(child);
                Value<T> value;
                if (refer<Integer>(name, value) or refer<Float>(name, value) or refer<Enumeration>(name, value)
                    or (boolean and refer<Boolean>(name, value)))
                {
                    return value;
                }
                if (boolean)
                {
                    return std::unexpected(not_found(child, "an integer, float, enumeration or boolean"));
                }
                return std::unexpected(not_found(child, "a float, integer or enumeration"));
            }

            result<void, std::string> configure(NodeBase<Node>& node, tinyxml2::XMLElement const* element)
            {
                return each(node.conditions, element, [](tinyxml2::XMLElement const*, std::string_view) -> result<bool, std::string>
                {
                    return false;
                });
            }

            result<void, std::string> configure(CategoryNode& node, tinyxml2::XMLElement const* element)
            {
                return each(node.conditions, element, [&](tinyxml2::XMLElement const* child, std::string_view tag) -> result<bool, std::string>
                {
                    if (tag != "pFeature")
                    {
                        return false;
                    }
                    // A vendor category can list features absent from its XML.
                    Node* feature = map_.get(text(child));
                    if (feature != nullptr)
                    {
                        node.feature_list.push_back(feature);
                    }
                    return true;
                });
            }

            result<void, std::string> configure(PortNode& node, tinyxml2::XMLElement const* element)
            {
                node.port = &port_;
                return each(node.conditions, element, [&](tinyxml2::XMLElement const* child, std::string_view tag) -> result<bool, std::string>
                {
                    if (tag == "ChunkID" or tag == "pChunkID")
                    {
                        node.chunk = true;
                        return true;
                    }
                    if (tag == "EventID")
                    {
                        return store(node.event_id, hex(child));
                    }
                    if (tag == "SwapEndianess")
                    {
                        auto swap = choice(child, "Yes", "No");
                        if (swap and *swap)
                        {
                            return std::unexpected(fail(element, "unsupported <SwapEndianess> Yes"));
                        }
                        return swap.transform([](bool) { return true; });
                    }
                    return false;
                });
            }

            template<typename T>
            result<void, std::string> configure(ValueNode<T>& node, tinyxml2::XMLElement const* element)
            {
                return each(node.conditions, element, [&](tinyxml2::XMLElement const* child, std::string_view tag) -> result<bool, std::string>
                {
                    if (tag == "Value" or tag == "ValueDefault")   { return store(node.value.source, number<T>(child)); }
                    if (tag == "pValue" or tag == "pValueDefault") { return store(node.value, value_of<T>(child)); }
                    if (tag == "pIndex") { return store(node.index.emplace(), value_of<int64_t>(child)); }
                    if (std::is_integral_v<T> and tag == "pValueCopy") { return store(node.copies.emplace_back(), value_of<T>(child)); }
                    if (tag == "ValueIndexed" or tag == "pValueIndexed")
                    {
                        auto key = index_key(child);
                        if (not key)
                        {
                            return std::unexpected(key.error());
                        }
                        Value<T>& entry = node.indexed.emplace_back(*key, Value<T>{}).second;
                        if (tag == "ValueIndexed")
                        {
                            return store(entry.source, number<T>(child));
                        }
                        return store(entry, value_of<T>(child));
                    }
                    if (tag == "Min")    { return store(node.minimum.emplace().source, number<T>(child)); }
                    if (tag == "pMin")   { return store(node.minimum.emplace(), value_of<T>(child)); }
                    if (tag == "Max")    { return store(node.maximum.emplace().source, number<T>(child)); }
                    if (tag == "pMax")   { return store(node.maximum.emplace(), value_of<T>(child)); }
                    if (tag == "Inc")    { return store(node.increment.emplace().source, number<T>(child)); }
                    if (tag == "pInc")   { return store(node.increment.emplace(), value_of<T>(child)); }
                    return false;
                });
            }

            result<void, std::string> configure(BooleanNode& node, tinyxml2::XMLElement const* element)
            {
                std::optional<bool> constant;
                auto configured = each(node.conditions, element, [&](tinyxml2::XMLElement const* child, std::string_view tag) -> result<bool, std::string>
                {
                    if (tag == "Value")    { return store(constant, boolean(child)); }
                    if (tag == "pValue")   { return store(node.value, value_of<int64_t>(child)); }
                    if (tag == "OnValue")  { return store(node.on, integer(child)); }
                    if (tag == "OffValue") { return store(node.off, integer(child)); }
                    return false;
                });
                if (constant)
                {
                    node.value.source = node.off;
                    if (*constant)
                    {
                        node.value.source = node.on;
                    }
                }
                return configured;
            }

            result<void, std::string> configure(CommandNode& node, tinyxml2::XMLElement const* element)
            {
                return each(node.conditions, element, [&](tinyxml2::XMLElement const* child, std::string_view tag) -> result<bool, std::string>
                {
                    if (tag == "Value")         { return store(node.value.source, integer(child)); }
                    if (tag == "pValue")        { return store(node.value, value_of<int64_t>(child)); }
                    if (tag == "CommandValue")  { return store(node.command_value.source, integer(child)); }
                    if (tag == "pCommandValue") { return store(node.command_value, value_of<int64_t>(child)); }
                    return false;
                });
            }

            result<void, std::string> configure(EnumerationNode& node, tinyxml2::XMLElement const* element)
            {
                return each(node.conditions, element, [&](tinyxml2::XMLElement const* child, std::string_view tag) -> result<bool, std::string>
                {
                    if (tag == "EnumEntry") { return true; }
                    if (tag == "Value")     { return store(node.value.source, integer(child)); }
                    if (tag == "pValue")    { return store(node.value, value_of<int64_t>(child)); }
                    return false;
                });
            }

            result<void, std::string> configure(EnumEntryNode& node, tinyxml2::XMLElement const* element)
            {
                return each(node.conditions, element, [&](tinyxml2::XMLElement const* child, std::string_view tag) -> result<bool, std::string>
                {
                    if (tag == "Value") { return store(node.entry_value, integer(child)); }
                    return false;
                });
            }

            result<void, std::string> configure(StringNode& node, tinyxml2::XMLElement const* element)
            {
                return each(node.conditions, element, [&](tinyxml2::XMLElement const* child, std::string_view tag) -> result<bool, std::string>
                {
                    if (tag == "Value")
                    {
                        node.constant = raw(child);
                        return true;
                    }
                    if (tag == "pValue")
                    {
                        node.node = map_.get<String>(text(child));
                        if (node.node == nullptr)
                        {
                            return std::unexpected(not_found(child, "a string"));
                        }
                        references_[current_].push_back(node.node);
                        return true;
                    }
                    return false;
                });
            }

            result<void, std::string> configure(MaskedIntRegNode& node, tinyxml2::XMLElement const* element)
            {
                bool const whole = std::string_view{element->Name()} == "IntReg";
                std::optional<int64_t> lsb;
                std::optional<int64_t> msb;
                auto handler = [&](tinyxml2::XMLElement const* child, std::string_view tag) -> result<bool, std::string>
                {
                    if (tag == "Sign")    { return store(node.is_signed, choice(child, "Signed", "Unsigned")); }
                    if (tag == "pLength") { return false; }
                    if (whole)            { return register_element(node.reg, child); }
                    if (tag == "StructEntry") { return true; }
                    if (tag == "LSB")     { return store(lsb, integer(child)); }
                    if (tag == "MSB")     { return store(msb, integer(child)); }
                    if (tag == "Bit")
                    {
                        auto stored = store(lsb, integer(child));
                        msb = lsb;
                        return stored;
                    }
                    return register_element(node.reg, child);
                };
                // StructEntry inherits the StructReg elements whose tag it does not have.
                if (std::string_view{element->Name()} == "StructEntry")
                {
                    auto inherited = [&](tinyxml2::XMLElement const* child, std::string_view tag) -> result<bool, std::string>
                    {
                        if (element->FirstChildElement(child->Name()) != nullptr)
                        {
                            return true;
                        }
                        return handler(child, tag);
                    };
                    auto shared = each(node.conditions, element->Parent()->ToElement(), inherited);
                    if (not shared)
                    {
                        return shared;
                    }
                }
                auto configured = each(node.conditions, element, handler);
                if (not configured)
                {
                    return configured;
                }
                auto valid = check_int_register(node.reg, element);
                if (not valid)
                {
                    return valid;
                }
                if (whole)
                {
                    node.msb = node.reg.bits() - 1;
                    return {};
                }
                if (not lsb or not msb)
                {
                    return std::unexpected(fail(element, "no <Bit>, or no <LSB> and <MSB>"));
                }

                int64_t const width = node.reg.bits();
                if (*lsb < 0 or *lsb >= width or *msb < 0 or *msb >= width)
                {
                    return std::unexpected(fail(element, "invalid bit range"));
                }
                // On a big-endian register, bit 0 is the most significant bit.
                int64_t low = *lsb;
                int64_t high = *msb;
                if (node.reg.big_endian)
                {
                    low = width - 1 - *lsb;
                    high = width - 1 - *msb;
                }
                if (low > high)
                {
                    return std::unexpected(fail(element, "invalid bit range"));
                }
                node.lsb = static_cast<uint32_t>(low);
                node.msb = static_cast<uint32_t>(high);
                return {};
            }

            result<void, std::string> configure(FloatRegNode& node, tinyxml2::XMLElement const* element)
            {
                auto configured = each(node.conditions, element, [&](tinyxml2::XMLElement const* child, std::string_view tag) -> result<bool, std::string>
                {
                    if (tag == "pLength") { return false; }
                    return register_element(node.reg, child);
                });
                if (not configured)
                {
                    return configured;
                }
                auto valid = check_int_register(node.reg, element);
                if (not valid)
                {
                    return valid;
                }
                if (node.reg.bits() != 32 and node.reg.bits() != 64)
                {
                    return std::unexpected(fail(element, "length is not 4 or 8 bytes"));
                }
                return {};
            }

            template<typename T>
            requires std::same_as<T, StringRegNode> or std::same_as<T, RegisterNode>
            result<void, std::string> configure(T& node, tinyxml2::XMLElement const* element)
            {
                auto configured = each(node.conditions, element, [&](tinyxml2::XMLElement const* child, std::string_view) -> result<bool, std::string>
                {
                    return register_element(node.reg, child);
                });
                if (not configured)
                {
                    return configured;
                }
                return check_register(node.reg, element);
            }

            template<typename T>
            result<bool, std::string> variable_element(Variables<T>& variables, std::vector<tinyxml2::XMLElement const*>& expressions,
                                                       tinyxml2::XMLElement const* child)
            {
                std::string_view const tag = child->Name();
                typename Variables<T>::Variable variable{.name = std::string{name_of(child)}};
                if (tag == "Expression")
                {
                    variable.source = Expression{expressions.size()};
                    expressions.push_back(child);
                }
                else if (tag == "Constant")
                {
                    auto stored = store(std::get<Value<T>>(variable.source).source, number<T>(child));
                    if (not stored)
                    {
                        return stored;
                    }
                }
                else if (tag == "pVariable")
                {
                    auto resolved = resolve_variable<T>(variable, child);
                    if (not resolved)
                    {
                        return std::unexpected(resolved.error());
                    }
                }
                else
                {
                    return false;
                }
                variables.variables.push_back(std::move(variable));
                return true;
            }

            // A variable name may end in .Value, .Min, .Max, .Inc or .Entry.<entry> for an enumeration entry's value.
            template<typename T>
            result<void, std::string> resolve_variable(typename Variables<T>::Variable& variable, tinyxml2::XMLElement const* child)
            {
                std::string_view suffix;
                std::size_t const dot = variable.name.find('.');
                if (dot != std::string::npos)
                {
                    suffix = std::string_view{variable.name}.substr(dot + 1);
                }

                if (suffix.starts_with("Entry."))
                {
                    Enumeration* enumeration = map_.get<Enumeration>(text(child));
                    if (enumeration == nullptr)
                    {
                        return std::unexpected(not_found(child, "an enumeration"));
                    }
                    std::string_view const entry_name = suffix.substr(6);
                    auto entries = enumeration->entries();
                    auto entry = std::ranges::find(entries, entry_name, &EnumEntry::name);
                    if (entry == entries.end())
                    {
                        return std::unexpected(fail(child->Parent()->ToElement(), "unknown entry '" + std::string{entry_name} + "' in <pVariable>"));
                    }
                    variable.source = *entry;
                    return {};
                }

                auto target = value_of<T>(child, true);
                if (not target)
                {
                    return std::unexpected(target.error());
                }
                variable.source = *target;
                if (suffix == "Min")      { variable.property = Property::Min; }
                else if (suffix == "Max") { variable.property = Property::Max; }
                else if (suffix == "Inc") { variable.property = Property::Inc; }
                else if (not suffix.empty() and suffix != "Value")
                {
                    return std::unexpected(fail(child->Parent()->ToElement(), "unsupported <pVariable> '" + variable.name + "'"));
                }
                bool const numeric = std::holds_alternative<Integer*>(target->source) or std::holds_alternative<Float*>(target->source);
                if (variable.property != Property::Value and not numeric)
                {
                    return std::unexpected(fail(child->Parent()->ToElement(), "<pVariable> '" + variable.name + "' needs an integer or a float"));
                }
                return {};
            }

            struct FormulaText
            {
                std::string_view tag;
                std::optional<std::string_view> text;
                Formula& formula;
            };

            // Expressions can use only earlier expressions, formulas any. Heights include referenced expressions. Missing
            // formula text reports "no <tag>". Errors name the element and tag.
            template<typename T>
            result<void, std::string> parse_formulas(Variables<T>& variables, std::span<tinyxml2::XMLElement const* const> expressions,
                                                     tinyxml2::XMLElement const* element, std::initializer_list<FormulaText> formulas)
            {
                std::vector<std::size_t> heights;
                std::string_view later;
                std::size_t deepest = 0;
                auto resolve = [&](std::string_view name) -> std::optional<std::size_t>
                {
                    auto index = variables.find(name);
                    if (not index or *index == Variables<T>::ARGUMENT)
                    {
                        return index;
                    }
                    auto const* expression = std::get_if<Expression>(&variables.variables[*index].source);
                    if (expression != nullptr and expression->index >= heights.size())
                    {
                        later = name;
                        return std::nullopt;
                    }
                    if (expression != nullptr)
                    {
                        deepest = std::max(deepest, heights[expression->index]);
                    }
                    return index;
                };
                for (tinyxml2::XMLElement const* expression : expressions)
                {
                    deepest = 0;
                    auto parsed = Formula::parse(raw(expression), resolve);
                    if (not later.empty())
                    {
                        return std::unexpected(fail(element, "<Expression> '" + std::string{name_of(expression)} + "' uses '"
                                                             + std::string{later} + "', which is not an earlier <Expression>"));
                    }
                    if (not parsed)
                    {
                        return std::unexpected(fail(element, "<Expression>: " + parsed.error()));
                    }
                    heights.push_back(parsed->height() + deepest);
                    variables.expressions.push_back(std::move(*parsed));
                }
                for (FormulaText const& formula : formulas)
                {
                    if (not formula.text)
                    {
                        return std::unexpected(fail(element, "no <" + std::string{formula.tag} + ">"));
                    }
                    deepest = 0;
                    auto parsed = Formula::parse(*formula.text, resolve);
                    if (not parsed)
                    {
                        return std::unexpected(fail(element, "<" + std::string{formula.tag} + ">: " + parsed.error()));
                    }
                    heights_[current_] = std::max(heights_[current_], parsed->height() + deepest);
                    formula.formula = std::move(*parsed);
                }
                return {};
            }

            template<typename T>
            result<void, std::string> configure(SwissKnifeNode<T>& node, tinyxml2::XMLElement const* element)
            {
                std::vector<tinyxml2::XMLElement const*> expressions;
                std::optional<std::string_view> text;
                auto configured = each(node.conditions, element, [&](tinyxml2::XMLElement const* child, std::string_view tag) -> result<bool, std::string>
                {
                    if (tag == "Formula")
                    {
                        text = raw(child);
                        return true;
                    }
                    return variable_element<T>(node.variables, expressions, child);
                });
                if (not configured)
                {
                    return configured;
                }
                return parse_formulas(node.variables, expressions, element, {{"Formula", text, node.formula}});
            }

            template<typename T>
            result<void, std::string> configure(ConverterNode<T>& node, tinyxml2::XMLElement const* element)
            {
                std::vector<tinyxml2::XMLElement const*> expressions;
                std::optional<std::string_view> to;
                std::optional<std::string_view> from;
                auto configured = each(node.conditions, element, [&](tinyxml2::XMLElement const* child, std::string_view tag) -> result<bool, std::string>
                {
                    if (tag == "FormulaTo")
                    {
                        to = raw(child);
                        return true;
                    }
                    if (tag == "FormulaFrom")
                    {
                        from = raw(child);
                        return true;
                    }
                    if (tag == "Slope")
                    {
                        node.varying = text(child) == "Varying";
                        return true;
                    }
                    if (tag == "pValue") { return store(node.value, value_of<T>(child)); }
                    return variable_element<T>(node.variables, expressions, child);
                });
                if (not configured)
                {
                    return configured;
                }
                return parse_formulas(node.variables, expressions, element, {{"FormulaTo", to, node.to}, {"FormulaFrom", from, node.from}});
            }

            // Reports the first reference cycle in document order or the first node beyond NodeMap::MAX_DEPTH.
            result<void, std::string> check_references() const
            {
                struct Step
                {
                    Node const* node;
                    std::span<Node const* const> targets;
                    std::size_t next;
                };
                std::vector<Step> path;
                std::unordered_map<Node const*, std::size_t> depths; // 0 while the node is on the path
                auto enter = [&](Node const* node)
                {
                    depths.emplace(node, 0);
                    std::span<Node const* const> targets;
                    auto references = references_.find(node);
                    if (references != references_.end())
                    {
                        targets = references->second;
                    }
                    path.push_back({node, targets, 0});
                };

                for (auto const& [start, element] : order_)
                {
                    if (depths.contains(start))
                    {
                        continue;
                    }
                    enter(start);
                    while (not path.empty())
                    {
                        Step& step = path.back();
                        if (step.next < step.targets.size())
                        {
                            Node const* target = step.targets[step.next];
                            ++step.next;
                            auto known = depths.find(target);
                            if (known == depths.end())
                            {
                                enter(target);
                            }
                            else if (known->second == 0)
                            {
                                std::string cycle = "cycle in references: ";
                                for (auto it = std::ranges::find(path, target, &Step::node); it != path.end(); ++it)
                                {
                                    cycle += it->node->name() + " -> ";
                                }
                                return std::unexpected(cycle + target->name());
                            }
                            continue;
                        }

                        std::size_t depth = 1;
                        auto height = heights_.find(step.node);
                        if (height != heights_.end())
                        {
                            depth += height->second;
                        }
                        std::size_t deepest = 0;
                        for (Node const* target : step.targets)
                        {
                            deepest = std::max(deepest, depths[target]);
                        }
                        depth += deepest;
                        if (depth > NodeMap::MAX_DEPTH)
                        {
                            auto node = std::ranges::find(order_, step.node, &std::pair<Node const*, tinyxml2::XMLElement const*>::first);
                            return std::unexpected(fail(node->second, "references and formulas nest deeper than " + std::to_string(NodeMap::MAX_DEPTH) + " levels"));
                        }
                        depths[step.node] = depth;
                        path.pop_back();
                    }
                }
                return {};
            }

            Port& port_;
            NodeMap& map_;
            Evaluation& evaluation_;
            std::unordered_map<std::string_view, PortNode*> ports_; // views of each port's own name
            std::vector<std::function<result<void, std::string>()>> pending_;

            Node const* current_{nullptr};
            std::vector<std::pair<Node const*, tinyxml2::XMLElement const*>> order_;
            std::unordered_map<Node const*, std::vector<Node const*>> references_;
            std::unordered_map<Node const*, std::size_t> heights_; // the deepest formula evaluation of a node
        };
    }

    result<NodeMap> NodeMap::parse(std::string_view xml, Port& port)
    {
        NodeMap map;
        auto version = Parser{port, map, *map.evaluation_}.parse(xml);
        if (not version)
        {
            return make_unexpected(Errc::invalid_xml, std::move(version.error()));
        }
        map.schema_version_ = *version;
        return map;
    }
}
