#ifndef KICKCAM_FRAME_H
#define KICKCAM_FRAME_H

#include <cstddef>
#include <cstdint>
#include <span>

#include "kickcam/duration.h"

namespace kickcam
{
    enum class FrameStatus
    {
        complete,
        missing_packets, // missing bytes keep their previous contents
        too_large,       // payload truncated to fit the buffer
        aborted,         // device error or unsupported payload layout
    };

    struct Frame
    {
        std::span<uint8_t> buffer; // caller-owned buffer passed to queue()
        std::size_t size;          // payload bytes written
        FrameStatus status;
        uint64_t block_id;
        uint32_t pixel_format;     // PFNC value
        uint32_t width;
        uint32_t height;
        uint32_t offset_x;
        uint32_t offset_y;
        uint16_t padding_x;
        uint16_t padding_y;
        nanoseconds device_timestamp; // 0 when the device has no timestamp counter or it overflows nanoseconds
        steady_clock::time_point host_timestamp; // time of frame completion
    };
}

#endif
