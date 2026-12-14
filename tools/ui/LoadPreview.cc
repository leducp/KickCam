#include "LoadPreview.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>

namespace kickcam::ui
{
    namespace
    {
        template<typename T>
        bool number(std::string_view text, T& value)
        {
            auto const [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            return error == std::errc{} and end == text.data() + text.size();
        }

        bool same(std::string_view a, std::string_view b, Kind kind)
        {
            if (a == b)
            {
                return true;
            }
            switch (kind)
            {
                case Kind::text:
                {
                    return false;
                }
                case Kind::integer:
                {
                    int64_t x = 0;
                    int64_t y = 0;
                    return number(a, x) and number(b, y) and x == y;
                }
                case Kind::real:
                {
                    double x = 0.0;
                    double y = 0.0;
                    if (not number(a, x) or not number(b, y))
                    {
                        return false;
                    }
                    return std::abs(x - y) <= 1e-6 * std::max({1.0, std::abs(x), std::abs(y)});
                }
            }
            return false;
        }
    }

    std::vector<Difference> differences(std::span<Setting const> now, std::span<Setting const> file,
                                        std::function<Kind(std::string_view feature)> const& kind_of)
    {
        std::vector<Difference> found;
        for (Setting const& wanted : file)
        {
            auto const current = std::ranges::find(now, wanted.feature, &Setting::feature);
            if (current == now.end())
            {
                std::string missing = "not readable now";
                if (wanted.feature.starts_with("KickCam."))
                {
                    missing = "neutral";
                }
                found.push_back({wanted.feature, missing, wanted.value});
                continue;
            }
            if (not same(current->value, wanted.value, kind_of(wanted.feature)))
            {
                found.push_back({wanted.feature, current->value, wanted.value});
            }
        }
        return found;
    }
}
