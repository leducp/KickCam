#ifndef KICKCAM_PLAYERONE_XML_H
#define KICKCAM_PLAYERONE_XML_H

#include <string>

#include "playerone/Model.h"

namespace kickcam::playerone
{
    // The GenICam XML of the register space of Registers.
    std::string description(Model const& model);
}

#endif
