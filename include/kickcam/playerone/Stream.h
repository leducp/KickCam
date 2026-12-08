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
        // Bytes of USB transfers kept queued, at least 16 KiB; 0 takes two frames, at most half of usbfs_memory_mb.
        // Linux counts them against usbfs_memory_mb, a budget every usbfs user shares.
        std::size_t in_flight{0};
    };

    // The frames of a camera. AcquisitionStart and AcquisitionStop, executed through the features, start and stop the
    // stream; without an open stream AcquisitionStart fails with Errc::not_available. Buffers stay queued across a
    // stop and a start; up to 32 may be queued at once, more is a misuse. A buffer smaller than PayloadSize comes back
    // unused with FrameStatus::too_large. The camera sends no timestamp: device_timestamp is 0.
    //
    // The stream works only inside wait(). AcquisitionStart wakes the sensor and returns: the camera starts 30 ms
    // later, when wait() is called once readiness(stream) is due, so execute() returning does not mean the camera is
    // armed; a request that fails then fails wait() and is sent again at the next one. A stop before then halts the
    // camera at once. From an exposure of 2 s, wait() also times the exposure, so a caller must call wait() during it,
    // when its readiness is due; a late call lengthens the exposure, nothing worse. wait() runs the control transfers
    // then due before it checks its deadline, so even a zero timeout takes a few milliseconds then, and runs only those
    // already due. A transfer the camera does not answer waits 500 ms and is retried once; a second timeout fails
    // wait(). An error found after a frame was taken comes from the next wait().
    //
    // close() stops the acquisition; the queued buffers are the caller's again. When the USB transfers cannot be
    // cancelled, close() fails and the transfers may still write into the queued buffers: keep them alive until a later
    // close() succeeds or, once the stream is destroyed after such a failure, until the device is destroyed; the
    // device then opens no other stream. Once it succeeded, close() does nothing.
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
