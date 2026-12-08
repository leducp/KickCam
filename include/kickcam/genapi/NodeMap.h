#ifndef KICKCAM_GENAPI_NODE_MAP_H
#define KICKCAM_GENAPI_NODE_MAP_H

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/genapi/Node.h"
#include "kickcam/genapi/Port.h"

namespace kickcam::genapi
{
    // SchemaMajorVersion, SchemaMinorVersion and SchemaSubMinorVersion come from RegisterDescription.
    struct SchemaVersion
    {
        int major;
        int minor;
        int subminor;

        auto operator<=>(SchemaVersion const&) const = default;
    };

    // Nodes share an epoch. Each node evaluates at most once per top-level read.
    struct Evaluation
    {
        uint64_t epoch{0};
        std::size_t depth{0};
    };

    class NodeMap
    {
    public:
        // Read depth counts each node and the height of each formula it evaluates. A read at the limit takes under
        // 200 KB of stack in optimized builds, over 1 MB in unoptimized ASan builds.
        static constexpr std::size_t MAX_DEPTH = 512;

        // The port must outlive the node map. The error names the node and the construct that failed.
        static result<NodeMap, std::string> parse(std::string_view xml, Port& port);

        SchemaVersion schema_version() const;
        void set_schema_version(SchemaVersion version);

        Evaluation& evaluation();

        // Requires a new name. The node can be found through any interface it implements.
        template<typename T>
        T& add(std::unique_ptr<T> node)
        {
            T& added = *node;
            std::apply([&added](auto&... index) { (insert(index, added), ...); }, indexes_);
            nodes_.push_back(std::move(node));
            return added;
        }

        // Returns nullptr when no T has this name.
        template<typename T = Node>
        T* get(std::string_view name) const
        {
            auto const& index = std::get<Index<T>>(indexes_);
            auto it = index.find(name);
            if (it == index.end())
            {
                return nullptr;
            }
            return it->second;
        }

    private:
        // Keys are views of each node's own name.
        template<typename T>
        using Index = std::unordered_map<std::string_view, T*>;

        template<typename Interface, typename T>
        static void insert(Index<Interface>& index, T& node)
        {
            if constexpr (std::is_base_of_v<Interface, T>)
            {
                index.emplace(node.name(), &node);
            }
        }

        SchemaVersion schema_version_{};
        std::unique_ptr<Evaluation> evaluation_{std::make_unique<Evaluation>()}; // nodes keep its address across moves
        std::vector<std::unique_ptr<Node>> nodes_;
        std::tuple<Index<Node>, Index<Integer>, Index<Float>, Index<Boolean>, Index<Command>,
                   Index<Enumeration>, Index<String>, Index<Register>, Index<Category>> indexes_;
    };

    // Parses numbers in the C locale. Booleans accept true/false, True/False or 1/0. Enumerations take an entry name
    // and strings take the text as given. Commands ignore the text. The detail names the feature and value; the code
    // is Errc::invalid_value for text that does not parse, else the write's.
    result<void, Error> set_from_text(NodeMap& map, std::string_view feature, std::string_view text);
}

#endif
