#ifndef KICKCAM_SYSTEM_H
#define KICKCAM_SYSTEM_H

#include <ctime>
#include <string>

#include "kickcam/Error.h"
#include "kickcam/duration.h"

namespace kickcam
{
    // Capture errno immediately after the failed call.
    std::unexpected<std::error_code> last_error();

    // Saturates at time_point::max() on overflow.
    steady_clock::time_point later(steady_clock::time_point from, nanoseconds delay);

    timespec timespec_of(nanoseconds duration);

    // Returns Errc::access_denied for a busy or denied node, Errc::device_lost for a missing node.
    result<int> open_node(std::string const& path, int flags);
}

#endif
