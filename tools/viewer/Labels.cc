#include "Labels.h"

#include <cctype>

namespace kickcam::viewer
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
}
