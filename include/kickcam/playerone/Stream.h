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
        // Bytes of USB transfers kept queued: 4 MiB covers about 10 ms of caller latency at full rate. Linux counts
        // them against usbfs_memory_mb, a budget every usbfs user shares.
        std::size_t in_flight{4 << 20};
    };

    // The frames of a camera. AcquisitionStart and AcquisitionStop, executed through the features, start and stop the
    // stream; without an open stream AcquisitionStart fails with Errc::not_available. Buffers stay queued across a
    // stop and a start; up to 32 may be queued at once. A buffer smaller than PayloadSize comes back unused with
    // FrameStatus::too_large. The camera sends no timestamp: device_timestamp is 0.
    //
    // The stream works only inside wait(): from an exposure of 2 s, wait() also times the exposure, so a caller must
    // call wait() during it; a late call lengthens the exposure, nothing worse.
    class Stream : public kickcam::Stream
    {
    public:
        // At most one stream per device. Fails with std::errc::not_enough_memory when in_flight is not below
        // usbfs_memory_mb.
        static result<std::unique_ptr<Stream>> open(Device& device, StreamOptions options = {});
    };
}

#endif
