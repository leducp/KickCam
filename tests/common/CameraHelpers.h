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
    result<std::unique_ptr<AnyCamera>> finish_camera(Opening<AnyCamera>& opening);

    struct Buffers
    {
        Buffers(std::size_t count, std::size_t size);

        std::vector<std::vector<uint8_t>> storage;
        std::vector<std::span<uint8_t>> spans;
    };

    std::size_t payload_size(AnyCamera& camera);

    result<void> start_camera(AnyCamera& camera, std::span<std::span<uint8_t> const> buffers);
    result<void> stop_camera(AnyCamera& camera);

    // Calls arrive before each 1 ms wait so a fake device can make progress.
    result<Frame> next_frame(AnyCamera& camera, nanoseconds timeout, std::function<void()> const& arrive = {});
}

#endif
