#ifndef KICKCAM_TOOLS_UI_LOAD_PREVIEW_H
#define KICKCAM_TOOLS_UI_LOAD_PREVIEW_H

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "kickcam/Parameters.h"

namespace kickcam::ui
{
    struct Difference
    {
        std::string feature;
        std::string now;
        std::string file;
    };

    // How a feature's values compare.
    enum class Kind
    {
        text,    // exactly
        integer, // by value
        real,    // by value, within a relative 1e-6
    };

    // The file's settings whose value differs from now, in the file's order. A KickCam.* line missing from now reads
    // "neutral", another feature "not readable now".
    std::vector<Difference> differences(std::span<Setting const> now, std::span<Setting const> file,
                                        std::function<Kind(std::string_view feature)> const& kind_of);
}

#endif
