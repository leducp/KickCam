#include <algorithm>
#include <array>

#include "common/CameraHelpers.h"
#include "kickcam/Control.h"
#include "kickcam/Readiness.h"
#include "finish.h"

namespace kickcam
{
    Buffers::Buffers(std::size_t count, std::size_t size)
        : storage(count, std::vector<uint8_t>(size))
    {
        for (auto& buffer : storage)
        {
            spans.push_back(buffer);
        }
    }

    std::size_t payload_size(AnyCamera& camera)
    {
        return kickcam::payload_size(camera.features()).value();
    }

    result<void> finish_camera(AnyCamera& camera)
    {
        return tools::until_done([&] { return camera.step(); }, camera);
    }

    result<void> start_camera(AnyCamera& camera, std::span<std::span<uint8_t> const> buffers)
    {
        camera.start(buffers);
        return finish_camera(camera);
    }

    result<void> stop_camera(AnyCamera& camera)
    {
        camera.stop();
        return finish_camera(camera);
    }

    result<Frame> next_frame(AnyCamera& camera, nanoseconds timeout, std::function<void()> const& arrive)
    {
        auto const deadline = steady_clock::now() + timeout;
        std::array<bool, 1> ready{};
        while (steady_clock::now() < deadline)
        {
            if (arrive)
            {
                arrive();
            }
            std::array const set{readiness(camera)};
            // A partial USB transfer leaves the descriptor quiet: feed packets again soon.
            if (auto waited = wait_any(set, ready, std::min(deadline, steady_clock::now() + 1ms)); not waited)
            {
                return std::unexpected(waited.error());
            }
            if (not ready[0])
            {
                continue;
            }
            if (auto stepped = camera.step(); not stepped)
            {
                return std::unexpected(stepped.error());
            }
            auto frame = camera.stream()->wait(0ns);
            if (frame or frame.error() != Errc::timeout)
            {
                return frame;
            }
        }
        return make_unexpected(Errc::timeout);
    }
}
