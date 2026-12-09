#ifndef KICKCAM_TOUPTEK_STREAM_H
#define KICKCAM_TOUPTEK_STREAM_H

#include <cstddef>
#include <memory>

#include "kickcam/Error.h"
#include "kickcam/Stream.h"
#include "kickcam/touptek/Device.h"

namespace kickcam::touptek
{
    struct StreamOptions
    {
        // Queued transfer bytes (minimum 16 KiB). Zero selects two frames capped at half the Linux usbfs_memory_mb
        // budget, shared by all processes.
        std::size_t in_flight{0};
    };

    // AcquisitionStart requires an open stream or returns Errc::not_available. AcquisitionStop preserves the queue for
    // the next start. Queue at most 32 buffers. Buffers smaller than PayloadSize return unused with
    // FrameStatus::too_large.
    //
    // AcquisitionStart returns Errc::busy at each pause of the start sequence, about 0.26 s in all: execute it again
    // from the device's ready_at() to send the next steps. A failed step fails it and stops the camera. Once it succeeds,
    // wait() drains old data until 20 ms of silence, then sends the trigger that starts the frames: a failure there fails
    // wait() and stops the camera. TriggerSoftware returns Errc::busy until then. A TriggerSoftware that cannot cancel
    // the transfers of a lost frame fails and stops the camera. AcquisitionStop, also during the start, halts at once.
    //
    // The camera sends no timestamp or counter. device_timestamp is 0, capture_timestamp the epoch. block_id counts
    // received frames, drops without a buffer and, after the first delivered frame, incomplete runs. If the host falls
    // behind, the stream discards the short frame and the following frame. SingleFrame ends on delivery or loss. A
    // failed USB transfer fails wait(), then streaming resumes with a later frame. Errors found after taking a frame
    // reach the next wait().
    //
    // close() stops immediately and returns queued buffers. If cancellation fails, transfers can still write to them.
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
