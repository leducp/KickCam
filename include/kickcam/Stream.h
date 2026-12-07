#ifndef KICKCAM_STREAM_H
#define KICKCAM_STREAM_H

#include <cstdint>
#include <span>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/duration.h"

namespace kickcam
{
    // The frames of a device, into buffers the caller owns. The device must outlive the stream; destruction closes
    // the stream.
    class Stream
    {
    public:
        virtual ~Stream() = default;

        // The buffer stays the caller's and comes back in a Frame. A frame that finds no queued buffer is dropped.
        virtual void queue(std::span<uint8_t> buffer) = 0;

        // Returns the next frame, in the order the device sent them. Fails with Errc::timeout when none came by the
        // deadline. Past the deadline it takes only what already arrived, so a zero timeout does not wait for a frame;
        // a backend may first run the control transfers then due, for a bounded time its stream documents.
        virtual result<Frame> wait(nanoseconds timeout) = 0;

        virtual result<void> close() = 0;
    };
}

#endif
