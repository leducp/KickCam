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
    // Return Errc::timeout at the deadline.
    template<typename D>
    result<std::unique_ptr<D>> finish(Opening<D>& opening, nanoseconds timeout = 5s)
    {
        auto const deadline = steady_clock::now() + timeout;
        while (true)
        {
            auto device = opening.step();
            if (device or device.error() != Errc::again)
            {
                return device;
            }
            if (steady_clock::now() >= deadline)
            {
                return make_unexpected(Errc::timeout);
            }
            std::this_thread::sleep_until(std::min(opening.ready_at(), deadline));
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

    template<typename D>
    result<std::unique_ptr<D>> finish(result<std::unique_ptr<D>> device, nanoseconds = 5s)
    {
        return device;
    }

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
