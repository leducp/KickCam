#ifndef KICKCAM_LISTING_H
#define KICKCAM_LISTING_H

#include <string_view>
#include <vector>

#include "kickcam/Discovery.h"
#include "kickcam/Error.h"
#include "kickcam/gev/Discovery.h"

namespace kickcam
{
    Discovered discovered(gev::Discovered const& device);

    // The rule find() applies to one camera, the transport prefix already removed from wanted.
    bool answers(Discovered const& camera, std::string_view wanted);

#if defined(__linux__)
    namespace uvc
    {
        result<std::vector<Discovered>> discover();
    }

    namespace realsense
    {
        // Gives the D455 sources of a UVC listing to the RealSense backend, under their source names.
        void claim(std::vector<Discovered>& sources);
    }

    namespace playerone
    {
        result<std::vector<Discovered>> discover();
    }

    namespace touptek
    {
        result<std::vector<Discovered>> discover();
    }

    namespace u3v
    {
        result<std::vector<Discovered>> discover();
    }
#endif
}

#endif
