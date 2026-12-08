#ifndef KICKCAM_TOOLS_COMMON_FINISH_H
#define KICKCAM_TOOLS_COMMON_FINISH_H

#include <algorithm>
#include <memory>
#include <thread>

#include "kickcam/Error.h"
#include "kickcam/Opening.h"
#include "kickcam/duration.h"

namespace kickcam::tools
{
    // Steps the opening, sleeping until it is ready again, 10 ms when it does not say. Errc::timeout after timeout.
    template<typename D>
    result<std::unique_ptr<D>> finish(result<std::unique_ptr<Opening<D>>> opening, nanoseconds timeout = 5s)
    {
        if (not opening)
        {
            return std::unexpected(opening.error());
        }
        auto const deadline = steady_clock::now() + timeout;
        while (true)
        {
            auto device = (*opening)->step();
            if (device or device.error() != Errc::busy)
            {
                return device;
            }
            auto const now = steady_clock::now();
            if (now >= deadline)
            {
                return make_unexpected(Errc::timeout);
            }
            steady_clock::time_point ready_at = (*opening)->ready_at();
            if (ready_at <= now)
            {
                ready_at = now + 10ms;
            }
            std::this_thread::sleep_until(std::min(ready_at, deadline));
        }
    }

    // A device whose open has no opening.
    template<typename D>
    result<std::unique_ptr<D>> finish(result<std::unique_ptr<D>> device, nanoseconds = 5s)
    {
        return device;
    }
}

#endif
