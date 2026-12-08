#include <algorithm>
#include <array>
#include <thread>

#include "common/CameraHelpers.h"
#include "kickcam/Readiness.h"
#include "finish.h"

namespace kickcam
{
    result<std::unique_ptr<AnyCamera>, Error> finish_camera(Opening<AnyCamera, Error>& opening)
    {
        while (true)
        {
            auto camera = opening.step();
            if (camera or (camera.error().code != Errc::busy and camera.error().code != Errc::again))
            {
                return camera;
            }
            if (camera.error().code == Errc::busy)
            {
                std::this_thread::sleep_until(opening.ready_at());
            }
        }
    }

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
        return static_cast<std::size_t>(camera.features().get<genapi::Integer>("PayloadSize")->get().value());
    }

    result<void> start_camera(AnyCamera& camera, std::span<std::span<uint8_t> const> buffers)
    {
        return tools::until_done([&] { return camera.start(buffers); }, camera);
    }

    result<void> stop_camera(AnyCamera& camera)
    {
        return tools::until_done([&] { return camera.stop(); }, camera);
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
