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

    namespace
    {
        result<void> named(result<void> done, std::string_view feature, std::string_view text)
        {
            if (not done)
            {
                return std::unexpected(Error{done.error().code, std::format("{}={}: {}", feature, text, done.error().message())});
            }
            return {};
        }

        std::unexpected<Error> unparsed(Node const& feature, std::string_view text, std::string_view kind)
        {
            return make_unexpected(Errc::invalid_value, std::format("{}: {} is not {}", feature.name(), text, kind));
        }
    }

    result<void> set_from_text(Node& feature, std::string_view text)
    {
        result<void> done = make_unexpected(Errc::not_available);
        if (auto* integer = dynamic_cast<Integer*>(&feature))
        {
            auto value = to_int(text);
            if (not value)
            {
                return unparsed(feature, text, "an integer");
            }
            done = integer->set(*value);
        }
        else if (auto* real = dynamic_cast<Float*>(&feature))
        {
            auto value = to_double(text);
            if (not value)
            {
                return unparsed(feature, text, "a number");
            }
            done = real->set(*value);
        }
        else if (auto* boolean = dynamic_cast<Boolean*>(&feature))
        {
            bool const value = text == "1" or text == "true" or text == "True";
            if (not value and text != "0" and text != "false" and text != "False")
            {
                return unparsed(feature, text, "a boolean");
            }
            done = boolean->set(value);
        }
        else if (auto* enumeration = dynamic_cast<Enumeration*>(&feature))
        {
            done = enumeration->set(text);
        }
        else if (auto* string = dynamic_cast<String*>(&feature))
        {
            done = string->set(text);
        }
        else if (auto* command = dynamic_cast<Command*>(&feature))
        {
            done = command->execute();
        }
        return named(std::move(done), feature.name(), text);
    }

    result<void> set_from_text(NodeMap& map, std::string_view feature, std::string_view text)
    {
        if (auto* node = map.get(feature))
        {
            return set_from_text(*node, text);
        }
        return named(make_unexpected(Errc::not_available), feature, text);
    }

    result<std::string> to_text(Node const& feature)
    {
        auto text = [](auto const& value) { return std::format("{}", value); };
        if (auto* integer = dynamic_cast<Integer const*>(&feature))
        {
            return integer->get().transform(text);
        }
        if (auto* real = dynamic_cast<Float const*>(&feature))
        {
            return real->get().transform(text);
        }
        if (auto* boolean = dynamic_cast<Boolean const*>(&feature))
        {
            return boolean->get().transform(text);
        }
        if (auto* enumeration = dynamic_cast<Enumeration const*>(&feature))
        {
            return enumeration->get().transform(text);
        }
        if (auto* string = dynamic_cast<String const*>(&feature))
        {
            return string->get();
        }
        return make_unexpected(Errc::not_available, std::format("{}: not an integer, float, boolean, enumeration or string", feature.name()));
    }
}
