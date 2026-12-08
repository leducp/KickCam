#ifndef KICKCAM_TOOLS_COMMON_FINISH_H
#define KICKCAM_TOOLS_COMMON_FINISH_H

#include <algorithm>
#include <array>
#include <memory>
#include <thread>
#include <tuple>
#include <utility>

#include "kickcam/Error.h"
#include "kickcam/Opening.h"
#include "kickcam/Readiness.h"
#include "kickcam/camera.h"
#include "kickcam/duration.h"

namespace kickcam::tools
{
    // Steps the opening, at once after Errc::again, else sleeping until it is ready again, 10 ms when it does not say.
    // Errc::timeout after timeout.
    template<typename D>
    result<std::unique_ptr<D>> finish(Opening<D>& opening, nanoseconds timeout = 5s)
    {
        auto const deadline = steady_clock::now() + timeout;
        while (true)
        {
            auto device = opening.step();
            if (device or (device.error() != Errc::busy and device.error() != Errc::again))
            {
                return device;
            }
            auto const now = steady_clock::now();
            if (now >= deadline)
            {
                return make_unexpected(Errc::timeout);
            }
            if (device.error() == Errc::again)
            {
                continue;
            }
            steady_clock::time_point ready_at = opening.ready_at();
            if (ready_at <= now)
            {
                ready_at = now + 10ms;
            }
            std::this_thread::sleep_until(std::min(ready_at, deadline));
        }
    }

    template<typename D>
    result<std::unique_ptr<D>> finish(result<std::unique_ptr<Opening<D>>> opening, nanoseconds timeout = 5s)
    {
        if (not opening)
        {
            return std::unexpected(opening.error());
        }
        return finish(**opening, timeout);
    }

    // A device whose open has no opening.
    template<typename D>
    result<std::unique_ptr<D>> finish(result<std::unique_ptr<D>> device, nanoseconds = 5s)
    {
        return device;
    }

    // D::open(args...), then the camera's opening.
    template<typename D, typename... Args>
    result<BasicCamera<D>> open_camera(Args&&... args)
    {
        auto device = finish(D::open(std::forward<Args>(args)...));
        if (not device)
        {
            return std::unexpected(device.error());
        }
        auto camera = finish(*BasicCamera<D>::opening(std::move(*device)));
        if (not camera)
        {
            return std::unexpected(camera.error());
        }
        return std::move(**camera);
    }

    // Calls again while call answers Errc::again, waiting on the readiness of waitable in between.
    template<typename Call, typename W>
    auto until_done(Call&& call, W const& waitable)
    {
        auto done = call();
        while (not done and done.error() == Errc::again)
        {
            std::array const set{readiness(waitable)};
            std::array<bool, 1> ready{};
            std::ignore = wait_any(set, ready, steady_clock::now() + 100ms);
            done = call();
        }
        return done;
    }

    // Calls again while call answers Errc::again: each call does its own device transaction.
    template<typename Call>
    auto until_done(Call&& call)
    {
        auto done = call();
        while (not done and done.error() == Errc::again)
        {
            done = call();
        }
        return done;
    }
}

#endif
