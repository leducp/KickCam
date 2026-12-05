#ifndef KICKCAM_GENAPI_NUMBER_H
#define KICKCAM_GENAPI_NUMBER_H

#include <cstdint>
#include <string_view>

#include "kickcam/Error.h"

namespace kickcam::genapi
{
    // HexOrDecimal: "0x" followed by hex digits, or decimal digits with an optional minus sign. invalid_value when
    // malformed, out_of_range when it does not fit.
    result<int64_t> to_int(std::string_view text);

    // Read in the C locale, whatever the process locale. invalid_value when malformed, out_of_range when it does not
    // fit.
    result<double> to_double(std::string_view text);

    // Clamps to the int64 range; NaN gives 0.
    int64_t saturate(double value);
}

#endif
