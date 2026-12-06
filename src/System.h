#ifndef KICKCAM_SYSTEM_H
#define KICKCAM_SYSTEM_H

#include <ctime>
#include <string>

#include "kickcam/Error.h"
#include "kickcam/duration.h"

namespace kickcam
{
    // errno in the system category, right after the system call that failed.
    std::unexpected<std::error_code> last_error();

    // from + delay, time_point::max() when it would overflow.
    steady_clock::time_point later(steady_clock::time_point from, nanoseconds delay);

    timespec timespec_of(nanoseconds duration);

    // open(2) of a device node: Errc::access_denied when refused or busy, Errc::device_lost when the node is gone.
    result<int> open_node(std::string const& path, int flags);
}

#endif
