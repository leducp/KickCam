#ifndef KICKCAM_DEVICE_H
#define KICKCAM_DEVICE_H

#include <string>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/Port.h"

namespace kickcam
{
    // A camera's register space, with the GenICam XML that describes it.
    class Device : public genapi::Port
    {
    public:
        virtual result<std::string> xml() = 0;

        // When a device that answered Errc::busy accepts again; min when it does not say.
        virtual steady_clock::time_point ready_at() const;
    };
}

#endif
