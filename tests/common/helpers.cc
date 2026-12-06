#include <cassert>
#include <format>
#include <utility>

#include "common/helpers.h"

namespace kickcam
{
    namespace
    {
        void read_under(genapi::NodeMap const& map, genapi::Category const& category, Reads& reads)
        {
            for (genapi::Node* feature : category.features())
            {
                auto const* sub = map.get<genapi::Category>(feature->name());
                if (sub != nullptr)
                {
                    read_under(map, *sub, reads);
                    continue;
                }
                auto access = feature->access();
                if (not access)
                {
                    reads.failed.push_back(std::format("{}: {}", feature->name(), access.error().message()));
                    continue;
                }
                if (not genapi::readable(*access))
                {
                    continue;
                }
                std::error_code error;
                if (auto const* integer = map.get<genapi::Integer>(feature->name()); integer != nullptr)
                {
                    error = integer->get().error_or({});
                }
                else if (auto const* real = map.get<genapi::Float>(feature->name()); real != nullptr)
                {
                    error = real->get().error_or({});
                }
                else if (auto const* boolean = map.get<genapi::Boolean>(feature->name()); boolean != nullptr)
                {
                    error = boolean->get().error_or({});
                }
                else if (auto const* enumeration = map.get<genapi::Enumeration>(feature->name()); enumeration != nullptr)
                {
                    error = enumeration->get().error_or({});
                }
                else if (auto const* text = map.get<genapi::String>(feature->name()); text != nullptr)
                {
                    error = text->get().error_or({});
                }
                ++reads.count;
                if (error)
                {
                    reads.failed.push_back(std::format("{}: {}", feature->name(), error.message()));
                }
            }
        }
    }

    std::vector<uint8_t> pattern(std::size_t size)
    {
        std::vector<uint8_t> bytes(size);
        for (std::size_t i = 0; i < size; ++i)
        {
            bytes[i] = static_cast<uint8_t>(i * 7 + i / 251);
        }
        return bytes;
    }

    gev::Socket open_socket()
    {
        auto socket = gev::Socket::open(0);
        assert(socket);
        return std::move(*socket);
    }

    Reads read_all(genapi::NodeMap const& map)
    {
        Reads reads;
        auto const* root = map.get<genapi::Category>("Root");
        if (root == nullptr)
        {
            reads.failed.push_back("no Root category");
            return reads;
        }
        read_under(map, *root, reads);
        return reads;
    }
}
