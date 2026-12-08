#ifndef KICKCAM_TESTS_COMMON_CAMERA_HELPERS_H
#define KICKCAM_TESTS_COMMON_CAMERA_HELPERS_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/Opening.h"
#include "kickcam/camera.h"
#include "kickcam/duration.h"

namespace kickcam
{
    // Steps the opening, at once after Errc::again, else sleeping until it is ready again.
    result<std::unique_ptr<AnyCamera>, Error> finish_camera(Opening<AnyCamera, Error>& opening);

    // count buffers of size bytes, and their spans for AnyCamera::start().
    struct Buffers
    {
        Buffers(std::size_t count, std::size_t size);

        std::vector<std::vector<uint8_t>> storage;
        std::vector<std::span<uint8_t>> spans;
    };

    std::size_t payload_size(AnyCamera& camera);

    // Calls start() or stop() until done, waiting on the camera's readiness in between.
    result<void> start_camera(AnyCamera& camera, std::span<std::span<uint8_t> const> buffers);
    result<void> stop_camera(AnyCamera& camera);

    // Waits on the camera's readiness in 1 ms slices, calling arrive before each, steps it and returns its next frame.
    result<Frame> next_frame(AnyCamera& camera, nanoseconds timeout, std::function<void()> const& arrive = {});
}

#endif
