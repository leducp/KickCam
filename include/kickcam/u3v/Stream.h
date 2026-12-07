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
        // Bytes of USB transfers kept queued; 0 takes two frames, at most half of usbfs_memory_mb. Linux counts them
        // against usbfs_memory_mb, a budget every usbfs user shares.
        std::size_t in_flight{0};
        // Payload bytes per transfer, rounded down to the device's alignment and packet size, at most in_flight.
        std::size_t transfer_size{std::size_t{1} << 20};
    };

    // The frames of stream channel 0. open() programs the transfers from the sizes the device requires at that time:
    // after a change of PayloadSize, or of anything else that shapes the payload, close the stream and open another.
    // The order: set the features, lock them (TLParamsLocked = 1, when the XML has it), open the stream and queue
    // buffers, execute AcquisitionStart; then AcquisitionStop, close the stream, unlock.
    //
    // Up to 32 buffers may be queued at once, more is a misuse. A buffer smaller than PayloadSize comes back unused
    // with FrameStatus::too_large. block_id is the device's: it restarts at 0 whenever the stream is enabled again,
    // after a recovery included. Without a queued buffer the device waits, then drops a frame (a block_id gap), cuts
    // it short (missing_packets) or sends an old one into the next buffer queued: the device_timestamp tells.
    //
    // A stream out of step or stalled is recovered within wait(): the frames in flight come back aborted, one per
    // wait(). An unplugged device fails wait() with Errc::device_lost.
    //
    // close() disables the stream; the queued buffers are the caller's again. When the USB transfers cannot be
    // cancelled, close() fails and the transfers may still write into the queued buffers: keep them alive until a later
    // close() succeeds or, once the stream is destroyed after such a failure, until the device is destroyed; the
    // device then opens no other stream. Once it succeeded, close() does nothing.
    class Stream : public kickcam::Stream
    {
    public:
        // At most one stream per device. Fails with Errc::not_available when the device has no stream channel or a
        // previous stream was destroyed with transfers it could not cancel, Errc::not_implemented when the channel
        // lacks the standard payload mode, Errc::out_of_range when the options cannot hold one transfer,
        // std::errc::not_enough_memory when in_flight is not below usbfs_memory_mb.
        static result<std::unique_ptr<Stream>> open(Device& device, StreamOptions options = {});
    };
}

#endif
