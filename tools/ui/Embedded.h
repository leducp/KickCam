#ifndef KICKCAM_TOOLS_UI_EMBEDDED_H
#define KICKCAM_TOOLS_UI_EMBEDDED_H

#include <span>
#include <string_view>

namespace kickcam::ui
{
    struct Embedded
    {
        std::string_view name;
        std::span<unsigned char const> data;
    };

    // Files built into the binary: the fonts of tools/ui/assets, and the licence of each component the binary holds.
    std::span<Embedded const> embedded_fonts();
    std::span<Embedded const> embedded_licences();
}

#endif
