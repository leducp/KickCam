#include "Labels.h"

#include <cctype>
#include <locale>
#include <sstream>
#include <string>

namespace kickcam::ui
{
    std::string spaced(std::string_view name)
    {
        std::string text;
        for (std::size_t i = 0; i < name.size(); ++i)
        {
            if (i > 0)
            {
                bool const digit = std::isdigit(static_cast<unsigned char>(name[i])) != 0;
                bool const previous_digit = std::isdigit(static_cast<unsigned char>(name[i - 1])) != 0;
                bool const upper = std::isupper(static_cast<unsigned char>(name[i])) != 0;
                bool const previous_lower = std::islower(static_cast<unsigned char>(name[i - 1])) != 0;
                if (digit != previous_digit or (upper and previous_lower))
                {
                    text += ' ';
                }
            }
            text += name[i];
        }
        return text;
    }

    std::string transport_of(std::string_view spec)
    {
        std::string_view const name = spec.substr(0, spec.find(':'));
        if (name == "gev")
        {
            return "GigE Vision";
        }
        if (name == "u3v")
        {
            return "USB3 Vision";
        }
        if (name == "uvc")
        {
            return "UVC";
        }
        if (name == "realsense")
        {
            return "RealSense";
        }
        if (name == "playerone")
        {
            return "Player One";
        }
        if (name == "touptek")
        {
            return "Touptek";
        }
        return std::string{name};
    }

    std::string_view source_of(Discovered const& camera)
    {
        std::string_view source = camera.source;
        if (source == camera.info.model)
        {
            return {};
        }
        if (source.starts_with(camera.info.model) and source.substr(camera.info.model.size()).starts_with(" - "))
        {
            source.remove_prefix(camera.info.model.size() + 3);
        }
        return source;
    }

    std::string parameter_file(Discovered const& camera)
    {
        std::string name = camera.info.serial;
        if (name.empty())
        {
            name = camera.info.model;
        }
        std::string_view const source = source_of(camera);
        if (not source.empty())
        {
            name += '-';
            name += source;
        }
        // Device text may hold path separators or start with a dot.
        for (char& c : name)
        {
            bool const kept = std::isalnum(static_cast<unsigned char>(c)) != 0 or c == '-' or c == '_' or c == '.';
            if (not kept)
            {
                c = '_';
            }
        }
        std::size_t const first = name.find_first_not_of('.');
        if (first == std::string::npos)
        {
            name.clear();
        }
        else
        {
            name.erase(0, first);
        }
        if (name.empty())
        {
            name = "camera";
        }
        return name + ".txt";
    }

    // Apple's libc++ has no std::from_chars for floating point.
    result<double> real_of(std::string_view text)
    {
        std::istringstream stream{std::string{text}};
        stream.imbue(std::locale::classic());
        double value = 0.0;
        stream >> value;
        if (stream.fail() or not stream.eof())
        {
            return make_unexpected(Errc::invalid_value);
        }
        return value;
    }
}
