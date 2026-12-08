#include <algorithm>

#include "Text.h"

namespace kickcam
{
    namespace
    {
        bool is_digit(char c)
        {
            return c >= '0' and c <= '9';
        }

        bool is_letter(char c)
        {
            return (c >= 'a' and c <= 'z') or (c >= 'A' and c <= 'Z');
        }
    }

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

    std::string identifier(std::string_view label, std::string_view prefix)
    {
        std::string name;
        bool word = true;
        for (char c : label)
        {
            if (not is_letter(c) and not is_digit(c))
            {
                word = true;
                continue;
            }
            if (word and c >= 'a' and c <= 'z')
            {
                c = static_cast<char>(c - 'a' + 'A');
            }
            name += c;
            word = false;
        }
        if (name.empty() or is_digit(name.front()))
        {
            name.insert(0, prefix);
        }
        return name;
    }
}
