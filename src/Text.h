#ifndef KICKCAM_TEXT_H
#define KICKCAM_TEXT_H

#include <string>
#include <string_view>

namespace kickcam
{
    // Compares ASCII letters without case, whatever the process locale.
    bool same_letters(std::string_view a, std::string_view b);

    // Converts labels to PascalCase. Prefixes an empty result or a leading digit.
    std::string identifier(std::string_view label, std::string_view prefix);
}

#endif
