#ifndef KICKCAM_TOOLS_VIEWER_LABELS_H
#define KICKCAM_TOOLS_VIEWER_LABELS_H

#include <string>
#include <string_view>

namespace kickcam::viewer
{
    // Displays BayerRG12Packed as "Bayer RG 12 Packed".
    std::string spaced(std::string_view name);
}

#endif
