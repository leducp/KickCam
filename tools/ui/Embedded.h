#ifndef KICKCAM_TOOLS_UI_EMBEDDED_H
#define KICKCAM_TOOLS_UI_EMBEDDED_H

#include <span>
#include <string_view>

namespace kickcam::ui
{
    struct Embedded
    {
        std::string_view name; // the file name, without its directory
        std::span<unsigned char const> data;
    };

    // The files of tools/ui/assets, built into the binary.
    std::span<Embedded const> embedded();
}

#endif
