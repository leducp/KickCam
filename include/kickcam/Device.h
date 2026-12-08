#ifndef KICKCAM_DEVICE_H
#define KICKCAM_DEVICE_H

#include <string>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/Port.h"

namespace kickcam
{
    // Register space addressed by the device's GenICam XML.
    class Device : public genapi::Port
    {
    public:
        virtual result<std::string> xml() = 0;

        // When a device that answered Errc::busy accepts again; min when it does not say.
        virtual steady_clock::time_point ready_at() const;
    };

    constexpr nanoseconds BUSY_RETRY = 10ms;

    // When to try again after the device answered Errc::busy: its ready_at(), or BUSY_RETRY from now without one.
    steady_clock::time_point retry_at(Device const& device, steady_clock::time_point now);
}

#endif
