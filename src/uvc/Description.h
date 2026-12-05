#ifndef KICKCAM_UVC_DESCRIPTION_H
#define KICKCAM_UVC_DESCRIPTION_H

#include <string>

#include "uvc/Model.h"

namespace kickcam::uvc
{
    // The model as SFNC features, in a GenICam XML over the register space of Registers.
    std::string describe(Model const& model);
}

#endif
