#ifndef KICKCAM_DEVICE_H
#define KICKCAM_DEVICE_H

#include <string>

#include "kickcam/Error.h"
#include "kickcam/genapi/Port.h"

namespace kickcam
{
    // A camera's register space, with the GenICam XML that describes it.
    class Device : public genapi::Port
    {
    public:
        virtual result<std::string> xml() = 0;
    };
}

#endif
