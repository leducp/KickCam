#ifndef KICKCAM_TOOLS_VIEWER_LABELS_H
#define KICKCAM_TOOLS_VIEWER_LABELS_H

#include <string>
#include <string_view>

namespace kickcam::viewer
{
    // A feature entry's name with spaces where words and numbers meet: BayerRG12Packed reads Bayer RG 12 Packed.
    std::string spaced(std::string_view name);
}

#endif
