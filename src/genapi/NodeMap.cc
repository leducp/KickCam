#include <format>
#include <utility>

#include "kickcam/Error.h"
#include "kickcam/genapi/NodeMap.h"
#include "genapi/Number.h"
#include "genapi/Parser.h"

namespace kickcam::genapi
{
    result<NodeMap> NodeMap::parse(std::string_view xml, Port& port)
    {
        auto parsed = Parser{port}.parse(xml);
        if (not parsed)
        {
            return make_unexpected(Errc::invalid_xml, std::move(parsed.error()));
        }
        return std::move(*parsed);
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

    result<void> set_from_text(NodeMap& map, std::string_view feature, std::string_view text)
    {
        result<void> done = make_unexpected(Errc::not_available);
        if (auto* integer = map.get<Integer>(feature))
        {
            auto value = to_int(text);
            if (not value)
            {
                return std::unexpected(Error{make_error_code(Errc::invalid_value), std::format("{}: {} is not an integer", feature, text)});
            }
            done = integer->set(*value);
        }
        else if (auto* real = map.get<Float>(feature))
        {
            auto value = to_double(text);
            if (not value)
            {
                return std::unexpected(Error{make_error_code(Errc::invalid_value), std::format("{}: {} is not a number", feature, text)});
            }
            done = real->set(*value);
        }
        else if (auto* boolean = map.get<Boolean>(feature))
        {
            bool const value = text == "1" or text == "true" or text == "True";
            if (not value and text != "0" and text != "false" and text != "False")
            {
                return std::unexpected(Error{make_error_code(Errc::invalid_value), std::format("{}: {} is not a boolean", feature, text)});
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
            return std::unexpected(Error{done.error().code, std::format("{}={}: {}", feature, text, done.error().message())});
        }
        return {};
    }
}
