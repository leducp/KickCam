#include "kickcam/Device.h"

namespace kickcam
{
    steady_clock::time_point Device::ready_at() const
    {
        return steady_clock::time_point::min();
    }
}
