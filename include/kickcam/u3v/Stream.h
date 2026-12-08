#ifndef KICKCAM_U3V_STREAM_H
#define KICKCAM_U3V_STREAM_H

#include <cstddef>
#include <memory>

#include "kickcam/Error.h"
#include "kickcam/Stream.h"
#include "kickcam/u3v/Device.h"

namespace kickcam::u3v
{
    struct StreamOptions
    {
        // Queued transfer bytes. Zero selects two frames capped at half the Linux usbfs_memory_mb budget, shared by all
        // processes.
        std::size_t in_flight{0};
        // Payload bytes per transfer, capped at in_flight and rounded down to the device alignment and packet size.
        std::size_t transfer_size{std::size_t{1} << 20};
    };

    // Channel 0 uses the payload sizes read at open. Reopen after any change that affects the payload. Set features,
    // set TLParamsLocked to 1 if present, open, queue buffers and execute AcquisitionStart. To finish, execute
    // AcquisitionStop, close and unlock.
    //
    // Queue at most 32 buffers. Buffers smaller than PayloadSize return unused with FrameStatus::too_large. Device
    // block IDs restart at 0 on every enable, including recovery. Without a buffer the device waits, then may drop a
    // frame (ID gap), send a short frame (missing_packets) or deliver an old frame. Check device_timestamp for stale
    // frames.
    //
    // wait() recovers from stalls or loss of stream position: it cancels the transfers, then, once they are reaped,
    // restarts the stream with control transfers that wait for the device's reply. It returns each in-flight frame as
    // aborted, one per call. If the restart fails, every wait() returns its error until close(). Unplugging returns
    // Errc::device_lost.
    //
    // close() disables the stream and returns queued buffers. If cancellation fails, transfers can still write to them:
    // close() fails and the next close() retries. Keep buffers alive until a close() succeeds, or until device
    // destruction if the stream is destroyed first. In that case the device refuses new streams. Once the transfers
    // are cancelled the stream is closed even if disabling the device failed: close() returns that error once and
    // further closes succeed and do nothing. wait() on a closed stream returns Errc::timeout at once.
    class Stream : public kickcam::Stream
    {
    public:
        // One stream per device. Returns Errc::not_available without a channel or after a previous stream left
        // uncancelled transfers. Errc::not_implemented means the channel lacks standard payload mode.
        // Errc::out_of_range means one transfer cannot fit the options. std::errc::not_enough_memory means in_flight
        // reaches or exceeds the usbfs_memory_mb limit.
        static result<std::unique_ptr<Stream>> open(Device& device, StreamOptions options = {});
    };
}

#endif
