#include "kickcam/Stream.h"

namespace kickcam
{
    CaptureMode Stream::capture_mode() const
    {
        return CaptureMode::zero_copy;
    }
}
