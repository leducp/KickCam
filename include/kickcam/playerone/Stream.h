#ifndef KICKCAM_PLAYERONE_STREAM_H
#define KICKCAM_PLAYERONE_STREAM_H

#include <cstddef>
#include <memory>

#include "kickcam/Error.h"
#include "kickcam/Stream.h"
#include "kickcam/playerone/Device.h"

namespace kickcam::playerone
{
    struct StreamOptions
    {
        // Queued transfer bytes (minimum 16 KiB). Zero selects two frames capped at half the Linux usbfs_memory_mb
        // budget, shared by all processes.
        std::size_t in_flight{0};
    };

    // AcquisitionStart requires an open stream or returns Errc::not_available. AcquisitionStop preserves the queue for
    // the next start. Queue at most 32 buffers. Buffers smaller than PayloadSize return unused with
    // FrameStatus::too_large. device_timestamp is always 0 and capture_timestamp the epoch.
    //
    // AcquisitionStart wakes the sensor and returns Errc::busy: execute it again from the device's ready_at(), 30 ms
    // later, to start capture. A failed request fails it and stops the camera. Stopping during this delay halts
    // immediately. For exposures of 2 s or longer, call wait() when due during exposure. A late call lengthens it.
    //
    // wait() runs due control transfers before checking its deadline: the steps of a long exposure, and the new start
    // each long exposure or malformed frame takes. A failed request there fails wait() and is retried on the next call.
    // Even wait(0ns) can take a few milliseconds. An unanswered transfer times out after 500 ms and retries once. A
    // second timeout fails wait(). Errors found after taking a frame reach the next wait().
    //
    // close() stops acquisition and returns queued buffers. If cancellation fails, transfers can still write to them.
    // Keep buffers alive until a later close() succeeds, or until device destruction if the stream is destroyed first.
    // In that case the device refuses new streams. Further closes after success do nothing.
    class Stream : public kickcam::Stream
    {
    public:
        // One stream per device. Returns Errc::not_available after a previous stream left uncancelled transfers,
        // Errc::out_of_range for nonzero in_flight below 16 KiB, or std::errc::not_enough_memory if it reaches or
        // exceeds the usbfs_memory_mb limit.
        static result<std::unique_ptr<Stream>> open(Device& device, StreamOptions options = {});
    };
}

#endif
