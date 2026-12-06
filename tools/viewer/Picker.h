#ifndef KICKCAM_TOOLS_VIEWER_PICKER_H
#define KICKCAM_TOOLS_VIEWER_PICKER_H

#include <optional>
#include <string>
#include <vector>

#include "kickcam/duration.h"
#include "find_device.h"

namespace kickcam::viewer
{
    // The cameras of every transport built in, to open one. Discovery blocks for the timeout: it runs on the frame
    // after the one that announces it, first when the picker is drawn the first time.
    class Picker
    {
    public:
        Picker(milliseconds timeout);

        // Returns the camera clicked.
        std::optional<tools::Found> draw();

        // Shown under the list, until the next discovery.
        void set_message(std::string message);

    private:
        void discover();

        milliseconds timeout_;
        int frames_to_discovery_{1}; // negative when no discovery is due
        std::vector<gev::Discovered> devices_;
#if defined(__linux__)
        std::vector<uvc::Discovered> sources_;
        std::vector<playerone::Discovered> cameras_;
#endif
        std::string message_;
    };
}

#endif
