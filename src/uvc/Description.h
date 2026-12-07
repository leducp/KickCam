#ifndef KICKCAM_UVC_DESCRIPTION_H
#define KICKCAM_UVC_DESCRIPTION_H

#include <cstddef>
#include <limits>
#include <string>

#include "uvc/Model.h"

namespace kickcam::uvc
{
    // What a backend built on uvc adds to a source's description.
    struct Extension
    {
        std::size_t first_control{std::numeric_limits<std::size_t>::max()}; // the controls from here on are its own
        std::string category;                                              // where they go without an SFNC name
    };

    // The model as SFNC features, in a GenICam XML over the register space of Registers.
    std::string describe(Model const& model, Extension const& extension = {});
}

#endif
