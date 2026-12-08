#ifndef KICKCAM_GENAPI_NUMBER_H
#define KICKCAM_GENAPI_NUMBER_H

#include <cstdint>
#include <string_view>

#include "kickcam/Error.h"

namespace kickcam::genapi
{
    // Accepts 0x-prefixed hex or signed decimal. Returns invalid_value for bad syntax or out_of_range if the value
    // cannot fit.
    result<int64_t> to_int(std::string_view text);

    // Uses the C locale. Returns invalid_value for bad syntax or out_of_range if the value cannot fit.
    result<double> to_double(std::string_view text);

    // Clamps to the int64 range; NaN gives 0.
    int64_t saturate(double value);
}

#endif
