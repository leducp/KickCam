#ifndef KICKCAM_GENAPI_PARSER_H
#define KICKCAM_GENAPI_PARSER_H

#include <concepts>
#include <functional>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include <tinyxml2.h>

#include "kickcam/Error.h"
#include "kickcam/genapi/NodeMap.h"
#include "genapi/RegisterNodes.h"
#include "genapi/SwissKnifeNodes.h"

namespace kickcam::genapi
{
    class Parser
    {
    public:
        Parser(Port& port);

        result<NodeMap, std::string> parse(std::string_view xml);

    private:
        // Build all nodes first so references can name nodes defined later.
        result<void, std::string> create(tinyxml2::XMLElement const* parent);
        result<void, std::string> create_node(tinyxml2::XMLElement const* element);
        result<void, std::string> create_knives(tinyxml2::XMLElement const* element);
        result<void, std::string> create_entries(EnumerationNode& enumeration, tinyxml2::XMLElement const* element);

        // Fails when the element has no Name, or a name already in the map.
        result<std::string, std::string> new_name(tinyxml2::XMLElement const* element) const;

        template<typename T>
        std::unique_ptr<T> make(std::string name, tinyxml2::XMLElement const* element);

        result<void, std::string> configure(NodeBase<Node>& node, tinyxml2::XMLElement const* element);
        result<void, std::string> configure(CategoryNode& node, tinyxml2::XMLElement const* element);
        result<void, std::string> configure(PortNode& node, tinyxml2::XMLElement const* element);
        result<void, std::string> configure(IntegerNode& node, tinyxml2::XMLElement const* element);
        result<void, std::string> configure(FloatNode& node, tinyxml2::XMLElement const* element);
        result<void, std::string> configure(BooleanNode& node, tinyxml2::XMLElement const* element);
        result<void, std::string> configure(CommandNode& node, tinyxml2::XMLElement const* element);
        result<void, std::string> configure(EnumerationNode& node, tinyxml2::XMLElement const* element);
        result<void, std::string> configure(EnumEntryNode& node, tinyxml2::XMLElement const* element);
        result<void, std::string> configure(StringNode& node, tinyxml2::XMLElement const* element);
        result<void, std::string> configure(IntRegNode& node, tinyxml2::XMLElement const* element);
        result<void, std::string> configure(MaskedIntRegNode& node, tinyxml2::XMLElement const* element);
        result<void, std::string> configure(FloatRegNode& node, tinyxml2::XMLElement const* element);

        template<typename T>
        requires std::same_as<T, StringRegNode> or std::same_as<T, RegisterNode>
        result<void, std::string> configure(T& node, tinyxml2::XMLElement const* element);

        template<typename Interface, typename T>
        result<void, std::string> configure(SwissKnifeNode<Interface, T>& node, tinyxml2::XMLElement const* element);
        template<typename Interface, typename T>
        result<void, std::string> configure(ConverterNode<Interface, T>& node, tinyxml2::XMLElement const* element);

        // Returns false for children other than pVariable, Constant and Expression.
        template<typename T>
        result<bool, std::string> variable_element(Variables& variables, std::vector<tinyxml2::XMLElement const*>& expressions,
                                                          tinyxml2::XMLElement const* child);
        result<void, std::string> resolve_variable(Variables::Variable& variable, tinyxml2::XMLElement const* child);

        // Expressions may refer only to earlier expressions. Returns the evaluation height of each, with the expressions
        // it reads.
        result<std::vector<std::size_t>, std::string> finish(Variables& variables,
                                                             std::span<tinyxml2::XMLElement const* const> expressions,
                                                             tinyxml2::XMLElement const* element);

        // expressions: the heights finish returned. Missing text reports "no <tag>". Errors name the element and tag.
        result<Formula, std::string> formula(Variables const& variables, std::span<std::size_t const> expressions,
                                                    tinyxml2::XMLElement const* element, std::string_view tag,
                                                    std::optional<std::string_view> text);

        // Runs handler on every child element. Children it does not handle must be common to all nodes.
        template<typename Handler>
        result<void, std::string> each(Conditions& conditions, tinyxml2::XMLElement const* element, Handler handler);

        result<bool, std::string> common(Conditions& conditions, tinyxml2::XMLElement const* child);

        result<bool, std::string> register_element(RegisterAccess& reg, tinyxml2::XMLElement const* child);

        // "unknown node" when the name is not in the map, "is not <kind>" when the node has another type.
        std::string not_found(tinyxml2::XMLElement const* child, std::string_view kind) const;
        // Both record the reference for check_references.
        result<IntValue, std::string> int_value(tinyxml2::XMLElement const* child);
        result<FloatValue, std::string> float_value(tinyxml2::XMLElement const* child);

        // Reports the first reference cycle in document order or the first node beyond NodeMap::MAX_DEPTH.
        result<void, std::string> check_references() const;

        Port& port_;
        NodeMap map_;
        std::unordered_map<std::string_view, PortNode*> ports_; // views of each port's own name
        std::vector<std::function<result<void, std::string>()>> pending_;

        Node const* current_{nullptr};
        std::vector<std::pair<Node const*, tinyxml2::XMLElement const*>> order_;
        std::unordered_map<Node const*, std::vector<Node const*>> references_;
        std::unordered_map<Node const*, std::size_t> heights_; // the deepest formula evaluation of a node
    };
}

#endif
