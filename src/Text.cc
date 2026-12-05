#include <algorithm>

#include "Text.h"

namespace kickcam
{
    bool same_letters(std::string_view a, std::string_view b)
    {
        auto lower = [](char c)
        {
            if (c >= 'A' and c <= 'Z')
            {
                return static_cast<char>(c - 'A' + 'a');
            }
            return c;
        };
        return std::ranges::equal(a, b, {}, lower, lower);
    }
}
