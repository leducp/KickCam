#include "LoadPreview.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <string_view>

namespace kickcam::ui
{
    namespace
    {
        bool number(std::string_view text, double& value)
        {
            auto const [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            return error == std::errc{} and end == text.data() + text.size();
        }

        bool same(std::string_view a, std::string_view b)
        {
            if (a == b)
            {
                return true;
            }
            double x = 0.0;
            double y = 0.0;
            if (not number(a, x) or not number(b, y))
            {
                return false;
            }
            return std::abs(x - y) <= 1e-6 * std::max({1.0, std::abs(x), std::abs(y)});
        }
    }

    std::vector<Difference> differences(std::span<Setting const> now, std::span<Setting const> file)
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
            if (not same(current->value, wanted.value))
            {
                found.push_back({wanted.feature, current->value, wanted.value});
            }
        }
        return found;
    }
}
