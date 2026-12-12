#ifndef KICKCAM_TOOLS_UI_LABELS_H
#define KICKCAM_TOOLS_UI_LABELS_H

#include <string>
#include <string_view>

namespace kickcam::ui
{
    // Displays BayerRG12Packed as "Bayer RG 12 Packed".
    std::string spaced(std::string_view name);

    // "GigE Vision" for a gev: spec.
    std::string transport_of(std::string_view spec);
}

#endif
