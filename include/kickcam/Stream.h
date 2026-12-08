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
        virtual result<Frame> wait(nanoseconds timeout) = 0;

        virtual result<void> close() = 0;

        virtual CaptureMode capture_mode() const;

        friend Readiness readiness(Stream const& stream);

    private:
        virtual Readiness current_readiness() const = 0;
    };
}

#endif
