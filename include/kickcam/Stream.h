#ifndef KICKCAM_STREAM_H
#define KICKCAM_STREAM_H

#include <cstdint>
#include <span>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/Readiness.h"
#include "kickcam/duration.h"

namespace kickcam
{
    enum class CaptureMode
    {
        zero_copy, // the driver or transfers write frames into the caller's buffers
        copy,      // each frame is copied into the caller's buffer from a driver mapping or received packets
    };

    // Counters are cumulative since the stream opened. A field the backend does not have stays 0.
    struct StreamStatus
    {
        CaptureMode capture_mode{CaptureMode::zero_copy};
        uint16_t packet_size{0};       // GVSP packet size in use, with IP and UDP headers
        int receive_buffer{0};         // the socket receive buffer granted: Linux caps it at net.core.rmem_max
        uint64_t frames_complete{0};
        uint64_t frames_incomplete{0}; // returned with another FrameStatus, or discarded half-received
        uint64_t frames_dropped{0};    // received by the backend without a queued buffer
    };

    // The caller owns the buffers. The device must outlive the stream. Destruction closes the stream. When
    // readiness(stream) shows work, call wait(0ns) until it returns Errc::timeout or the caller's frame bound.
    // Readiness stays set while frames are left: frames past the bound wait for the next round.
    class Stream
    {
    public:
        virtual ~Stream() = default;

        // Returns the queued buffer in a Frame. Drops frames that arrive without a queued buffer.
        virtual void queue(std::span<uint8_t> buffer) = 0;

        // Returns frames in device order or Errc::timeout if none arrived by the deadline. After the deadline,
        // processes only frames already received. Even wait(0ns) may run due control transfers up to the backend's
        // documented limit.
        result<Frame> wait(nanoseconds timeout);

        virtual result<void> close() = 0;

        StreamStatus status() const;

        friend Readiness readiness(Stream const& stream);

    private:
        virtual result<Frame> next_frame(nanoseconds timeout) = 0;
        // Counts only the frames the backend never returns: status() adds the frames wait() returned.
        virtual StreamStatus current_status() const;
        virtual Readiness current_readiness() const = 0;

        uint64_t frames_complete_{0};
        uint64_t frames_incomplete_{0};
    };
}

#endif
