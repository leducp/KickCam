#include "kickcam/Device.h"

namespace kickcam
{
    steady_clock::time_point Device::ready_at() const
    {
        return steady_clock::time_point::min();
    }

    steady_clock::time_point retry_at(Device const& device, steady_clock::time_point now)
    {
        if (device.ready_at() > now)
        {
            return device.ready_at();
        }
        return now + BUSY_RETRY;
    }
}
