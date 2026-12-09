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

    constexpr char const* to_string(FrameStatus status)
    {
        switch (status)
        {
            case FrameStatus::complete:        { return "complete"; }
            case FrameStatus::missing_packets: { return "missing packets"; }
            case FrameStatus::too_large:       { return "too large"; }
            case FrameStatus::aborted:         { return "aborted"; }
        }
        return "?";
    }

    enum class CaptureEvent
    {
        unknown,
        start_of_exposure,
        start_of_frame, // the first pixel left the sensor: readout started
        end_of_frame,   // the last pixel left the sensor or reached the host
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
        nanoseconds device_timestamp;               // the camera's own clock; 0 without one or past nanoseconds
        steady_clock::time_point host_timestamp;    // steady_clock: frame completion on this host
        steady_clock::time_point capture_timestamp; // steady_clock: capture_event on this host; the epoch if unknown
        CaptureEvent capture_event;                 // unknown when capture_timestamp is the epoch
    };
}

#endif
