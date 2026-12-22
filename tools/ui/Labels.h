#ifndef KICKCAM_TOOLS_UI_LABELS_H
#define KICKCAM_TOOLS_UI_LABELS_H

#include <cstdint>
#include <string>
#include <string_view>

#include "kickcam/Discovery.h"
#include "kickcam/Error.h"

namespace kickcam::ui
{
    // Displays BayerRG12Packed as "Bayer RG 12 Packed".
    std::string spaced(std::string_view name);

    // "GigE Vision" for a gev: spec.
    std::string transport_of(std::string_view spec);

    // The source of a device with several, without the model UVC repeats: empty for "Integrated Camera", "Integrated IR
    // Camera" for "Integrated Camera - Integrated IR Camera".
    std::string_view source_of(Discovered const& camera);

    // The default parameter file: the serial, else the model, then the source, as a file name in the working directory.
    std::string parameter_file(Discovered const& camera);

    // "16 to 4096, step 4 px". A limit at the end of the type means the camera gives none: "up to 5", empty without any.
    std::string range_text(int64_t min, int64_t max, int64_t inc, std::string_view unit);
    std::string range_text(double min, double max, std::string_view unit);

    // A whole decimal number, such as genapi::to_text writes; Errc::invalid_value otherwise.
    result<double> real_of(std::string_view text);
}

#endif
