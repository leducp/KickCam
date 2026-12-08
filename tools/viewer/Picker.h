#ifndef KICKCAM_TOOLS_VIEWER_PICKER_H
#define KICKCAM_TOOLS_VIEWER_PICKER_H

#include <optional>
#include <string>

#include "kickcam/duration.h"
#include "find_device.h"

namespace kickcam::viewer
{
    // Discovery blocks until the timeout. Draw its status one frame before starting it, including on first use.
    class Picker
    {
    public:
        Picker(milliseconds timeout);

        std::optional<tools::Found> draw();

        // Shown under the list, until the next discovery.
        void set_message(std::string message);

    private:
        milliseconds timeout_;
        int frames_to_discovery_{1}; // negative when no discovery is due
        tools::Cameras found_;
        std::string message_;
    };
}

#endif
