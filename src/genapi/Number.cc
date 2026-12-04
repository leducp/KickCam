#include <charconv>
#include <cmath>
#include <limits>
#include <locale>
#include <sstream>
#include <string>

#include "genapi/Number.h"

namespace kickcam::genapi
{
    result<int64_t> to_int(std::string_view text)
    {
        char const* const end = text.data() + text.size();
        std::from_chars_result parsed{};
        int64_t number = 0;
        if (text.starts_with("0x") or text.starts_with("0X"))
        {
            uint64_t raw = 0;
            parsed = std::from_chars(text.data() + 2, end, raw, 16);
            number = static_cast<int64_t>(raw);
        }
        else
        {
            parsed = std::from_chars(text.data(), end, number);
        }
        if (text.empty() or parsed.ptr != end or parsed.ec == std::errc::invalid_argument)
        {
            return make_unexpected(Errc::invalid_value);
        }
        if (parsed.ec == std::errc::result_out_of_range)
        {
            return make_unexpected(Errc::out_of_range);
        }
        return number;
    }

    // std::from_chars for double is missing from the libc++ of older macOS.
    result<double> to_double(std::string_view text)
    {
        std::istringstream stream{std::string{text}};
        stream.imbue(std::locale::classic());
        double number = 0.0;
        stream >> number;
        // A failed read leaves 0, except on overflow, which leaves the largest value or an infinity.
        if (stream.fail() and number != 0.0)
        {
            return make_unexpected(Errc::out_of_range);
        }
        if (stream.fail() or not stream.eof())
        {
            return make_unexpected(Errc::invalid_value);
        }
        return number;
    }

    int64_t saturate(double value)
    {
        if (std::isnan(value))
        {
            return 0;
        }
        if (value >= 0x1p63)
        {
            return std::numeric_limits<int64_t>::max();
        }
        if (value < -0x1p63)
        {
            return std::numeric_limits<int64_t>::min();
        }
        return static_cast<int64_t>(value);
    }
}
