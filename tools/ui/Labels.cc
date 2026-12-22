#include "Labels.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <locale>
#include <sstream>
#include <string>

namespace kickcam::ui
{
    namespace
    {
        // Six significant digits, without an exponent for the magnitudes cameras use.
        std::string number(double value)
        {
            double const magnitude = std::abs(value);
            if (magnitude >= 1e15 or (magnitude > 0.0 and magnitude < 1e-4))
            {
                return std::format("{:.6g}", value);
            }
            int decimals = 5;
            if (magnitude >= 1.0)
            {
                decimals = std::max(0, 5 - static_cast<int>(std::log10(magnitude)));
            }
            else if (magnitude > 0.0)
            {
                decimals = 5 - static_cast<int>(std::floor(std::log10(magnitude)));
            }
            std::string text = std::format("{:.{}f}", value, decimals);
            if (text.contains('.'))
            {
                text.erase(text.find_last_not_of('0') + 1);
                if (text.ends_with('.'))
                {
                    text.pop_back();
                }
            }
            return text;
        }

        std::string between(std::string const& min, std::string const& max)
        {
            if (min.empty() and max.empty())
            {
                return {};
            }
            if (min.empty())
            {
                return "up to " + max;
            }
            if (max.empty())
            {
                return "from " + min;
            }
            return min + " to " + max;
        }

        std::string with_unit(std::string text, std::string_view unit)
        {
            if (not text.empty() and not unit.empty())
            {
                text += ' ';
                text += unit;
            }
            return text;
        }
    }

    std::string range_text(int64_t min, int64_t max, int64_t inc, std::string_view unit)
    {
        std::string low;
        std::string high;
        if (min != std::numeric_limits<int64_t>::min())
        {
            low = std::format("{}", min);
        }
        if (max != std::numeric_limits<int64_t>::max())
        {
            high = std::format("{}", max);
        }
        std::string text = between(low, high);
        if (not text.empty() and inc != 1)
        {
            text += std::format(", step {}", inc);
        }
        return with_unit(std::move(text), unit);
    }

    std::string range_text(double min, double max, std::string_view unit)
    {
        std::string low;
        std::string high;
        if (min > std::numeric_limits<double>::lowest())
        {
            low = number(min);
        }
        if (max < std::numeric_limits<double>::max())
        {
            high = number(max);
        }
        return with_unit(between(low, high), unit);
    }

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
