#ifndef KICKCAM_GENAPI_NODE_MAP_H
#define KICKCAM_GENAPI_NODE_MAP_H

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/genapi/Node.h"
#include "kickcam/genapi/Port.h"

namespace kickcam::genapi
{
    struct SchemaVersion
    {
        int major;
        int minor;
        int subminor;

        auto operator<=>(SchemaVersion const&) const = default;
    };

    struct Evaluation;

    class NodeMap
    {
    public:
        // Read depth counts each node and the height of each formula it evaluates. A read at the limit takes under
        // 200 KB of stack in optimized builds, over 1 MB in unoptimized ASan builds.
        static constexpr std::size_t MAX_DEPTH = 512;

        // The port must outlive the map. Errc::invalid_xml carries the failing node and construct in detail.
        static result<NodeMap> parse(std::string_view xml, Port& port);

        NodeMap();
        NodeMap(NodeMap&&) noexcept;
        NodeMap& operator=(NodeMap&&) noexcept;
        ~NodeMap();

        SchemaVersion schema_version() const;

        // Requires a new name. The node can be found through any interface it implements.
        template<typename T>
        T& add(std::unique_ptr<T> node)
        {
            T& added = *node;
            index_.emplace(added.name(), &added);
            nodes_.push_back(std::move(node));
            return added;
        }

        // Returns nullptr when no T has this name.
        template<typename T = Node>
        T* get(std::string_view name) const
        {
            auto it = index_.find(name);
            if (it == index_.end())
            {
                return nullptr;
            }
            return dynamic_cast<T*>(it->second);
        }

    private:
        SchemaVersion schema_version_{};
        std::unique_ptr<Evaluation> evaluation_; // nodes keep its address across moves
        std::vector<std::unique_ptr<Node>> nodes_;
        std::unordered_map<std::string_view, Node*> index_; // keys are views of each node's own name
    };

    // Parses numbers in the C locale. Booleans accept true/false, True/False or 1/0. Enumerations take an entry name
    // and strings take the text as given. Commands ignore the text. The detail names the feature and value; the code
    // is Errc::invalid_value for text that does not parse, Errc::not_available for a register or category, else the
    // write's.
    result<void> set_from_text(Node& feature, std::string_view text);

    // Errc::not_available when the map has no such feature.
    result<void> set_from_text(NodeMap& map, std::string_view feature, std::string_view text);

    // Integers and floats in decimal, booleans as true/false, enumerations as the entry name: set_from_text reads
    // the text back. Errc::not_available for a command, register or category.
    result<std::string> to_text(Node const& feature);
}

#endif
