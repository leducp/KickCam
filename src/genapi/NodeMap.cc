#include <charconv>
#include <format>

#include "kickcam/Error.h"
#include "kickcam/genapi/NodeMap.h"
#include "genapi/Parser.h"

namespace kickcam::genapi
{
    result<NodeMap, std::string> NodeMap::parse(std::string_view xml, Port& port)
    {
        return Parser{port}.parse(xml);
    }

    SchemaVersion NodeMap::schema_version() const
    {
        return schema_version_;
    }

    void NodeMap::set_schema_version(SchemaVersion version)
    {
        schema_version_ = version;
    }

    Evaluation& NodeMap::evaluation()
    {
        return *evaluation_;
    }

    result<void, std::string> set_from_text(NodeMap& map, std::string_view feature, std::string_view text)
    {
        char const* const end = text.data() + text.size();
        result<void> done = make_unexpected(Errc::not_available);
        if (auto* integer = map.get<Integer>(feature))
        {
            int64_t value = 0;
            auto const parsed = std::from_chars(text.data(), end, value);
            if (parsed.ec != std::errc{} or parsed.ptr != end)
            {
                return std::unexpected(std::format("{}: {} is not an integer", feature, text));
            }
            done = integer->set(value);
        }
        else if (auto* real = map.get<Float>(feature))
        {
            double value = 0.0;
            auto const parsed = std::from_chars(text.data(), end, value);
            if (parsed.ec != std::errc{} or parsed.ptr != end)
            {
                return std::unexpected(std::format("{}: {} is not a number", feature, text));
            }
            done = real->set(value);
        }
        else if (auto* boolean = map.get<Boolean>(feature))
        {
            bool const value = text == "1" or text == "true" or text == "True";
            if (not value and text != "0" and text != "false" and text != "False")
            {
                return std::unexpected(std::format("{}: {} is not a boolean", feature, text));
            }
            done = boolean->set(value);
        }
        else if (auto* enumeration = map.get<Enumeration>(feature))
        {
            done = enumeration->set(text);
        }
        else if (auto* string = map.get<String>(feature))
        {
            done = string->set(text);
        }
        else if (auto* command = map.get<Command>(feature))
        {
            done = command->execute();
        }
        if (not done)
        {
            return std::unexpected(std::format("{}={}: {}", feature, text, done.error().message()));
        }
        return {};
    }
}
