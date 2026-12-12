#ifndef KICKCAM_TOOLS_UI_LOAD_PREVIEW_H
#define KICKCAM_TOOLS_UI_LOAD_PREVIEW_H

#include <span>
#include <string>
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

    // The file's settings whose value differs from now, in the file's order. Numbers compare by value. A KickCam.* line
    // missing from now reads "neutral", another feature "not readable now".
    std::vector<Difference> differences(std::span<Setting const> now, std::span<Setting const> file);
}

#endif
