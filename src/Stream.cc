#include "kickcam/Stream.h"

namespace kickcam
{
    result<Frame> Stream::wait(nanoseconds timeout)
    {
        auto frame = next_frame(timeout);
        if (frame and frame->status == FrameStatus::complete)
        {
            ++frames_complete_;
        }
        else if (frame)
        {
            ++frames_incomplete_;
        }
        return frame;
    }

    StreamStatus Stream::status() const
    {
        StreamStatus status = current_status();
        status.frames_complete += frames_complete_;
        status.frames_incomplete += frames_incomplete_;
        return status;
    }

    StreamStatus Stream::current_status() const
    {
        return {};
    }
}
