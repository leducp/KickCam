#ifndef KICKCAM_TEXT_H
#define KICKCAM_TEXT_H

#include <string_view>

namespace kickcam
{
    // Compares ASCII letters without case, whatever the process locale.
    bool same_letters(std::string_view a, std::string_view b);
}

#endif
