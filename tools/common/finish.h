#ifndef KICKCAM_TOOLS_COMMON_FINISH_H
#define KICKCAM_TOOLS_COMMON_FINISH_H

#include <array>
#include <memory>
#include <utility>

#include "kickcam/Error.h"
#include "kickcam/Opening.h"
#include "kickcam/Readiness.h"
#include "kickcam/camera.h"
#include "kickcam/duration.h"

namespace kickcam::tools
{
    struct AtOnce
    {
        friend Readiness readiness(AtOnce)
        {
            return {{}, steady_clock::time_point::min()};
        }
    };

    // Repeats call while it fails with Errc::again, waiting for waitable in between. Errc::timeout after the timeout.
    template<typename Call, Waitable W = AtOnce>
    auto until_done(Call&& call, W const& waitable = {}, nanoseconds timeout = 5s)
    {
        auto const deadline = steady_clock::now() + timeout;
        auto done = call();
        std::array<bool, 1> ready{};
        while (not done and done.error() == Errc::again)
        {
            if (steady_clock::now() >= deadline)
            {
                return decltype(done){make_unexpected(Errc::timeout)};
            }
            std::array const set{readiness(waitable)};
            if (auto waited = wait_any(set, ready, deadline); not waited)
            {
                return decltype(done){std::unexpected(waited.error())};
            }
            done = call();
        }
        return done;
    }

    template<typename D>
    result<std::unique_ptr<D>> finish(Opening<D>& opening, nanoseconds timeout = 5s)
    {
        return until_done([&] { return opening.step(); }, opening, timeout);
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
}

#endif
