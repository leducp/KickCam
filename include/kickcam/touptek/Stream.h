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
        // Bytes of USB transfers kept queued, at least 16 KiB; 0 takes two frames, at most half of usbfs_memory_mb.
        // Linux counts them against usbfs_memory_mb, a budget every usbfs user shares.
        std::size_t in_flight{0};
    };

    // The frames of a camera. AcquisitionStart and AcquisitionStop, executed through the features, start and stop the
    // stream; without an open stream AcquisitionStart fails with Errc::not_available. Buffers stay queued across a
    // stop and a start; up to 32 may be queued at once, more is a misuse. A buffer smaller than PayloadSize comes back
    // unused with FrameStatus::too_large.
    //
    // The camera wants pauses between the requests of a start (about 0.26 s in all) and of a stop (0.1 s), and a start
    // reads what an earlier stream left until the camera is quiet for 20 ms. AcquisitionStart and AcquisitionStop send
    // the requests up to the first pause and return: execute() returning does not mean the camera is armed or stopped.
    // wait() sends the rest once readiness(stream) is due; a zero timeout sends only those already due. A request that
    // fails there fails wait() and stops the stream at once. TriggerSoftware fails with Errc::busy until the start is
    // done. A stop during a start halts the camera at once; a start during a stop follows it.
    //
    // The camera sends no frame counter and no timestamp: device_timestamp is 0, and block_id counts the frames
    // received, those dropped for want of a buffer and, once a start delivered a frame, the runs of data that were no
    // whole frame. Such data is discarded: a frame the camera cut short when the host fell behind, and the frame after
    // it. In SingleFrame mode the acquisition ends with the frame, or when it is lost.
    //
    // A failed USB transfer fails wait(); the stream goes on with a later frame. An error found after a frame was
    // taken comes from the next wait().
    //
    // close() stops the acquisition at once, without the pause of a stop; the queued buffers are the caller's again.
    // When the USB transfers cannot be cancelled, close() fails and the transfers may still write into the queued
    // buffers: keep them alive until a later close() succeeds or, once the stream is destroyed after such a failure,
    // until the device is destroyed; the device then opens no other stream. Once it succeeded, close() does nothing.
    class Stream : public kickcam::Stream
    {
    public:
        // At most one stream per device. Fails with Errc::not_available when a previous stream was destroyed with
        // transfers it could not cancel, Errc::out_of_range when in_flight is below 16 KiB, and with
        // std::errc::not_enough_memory when it is not below usbfs_memory_mb.
        static result<std::unique_ptr<Stream>> open(Device& device, StreamOptions options = {});
    };
}

#endif
