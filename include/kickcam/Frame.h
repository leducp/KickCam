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
        missing_packets, // part of the payload never arrived: the buffer keeps its old bytes there
        too_large,       // the payload did not fit the buffer and was cut
        aborted,         // the device reported an error, or sent a payload KickCam cannot place
    };

    struct Frame
    {
        std::span<uint8_t> buffer; // the caller's buffer, as queued
        std::size_t size;          // payload bytes written into it
        FrameStatus status;
        uint64_t block_id;
        uint32_t pixel_format;     // PFNC value
        uint32_t width;
        uint32_t height;
        uint32_t offset_x;
        uint32_t offset_y;
        uint16_t padding_x;
        uint16_t padding_y;
        nanoseconds device_timestamp; // 0 when the device has no timestamp counter
        steady_clock::time_point host_timestamp; // when the frame was finished
    };
}

#endif
