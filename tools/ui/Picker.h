#ifndef KICKCAM_TOOLS_UI_PICKER_H
#define KICKCAM_TOOLS_UI_PICKER_H

#include <array>
#include <optional>
#include <string>
#include <string_view>

#include "kickcam/Discovery.h"
#include "kickcam/duration.h"

namespace kickcam::ui
{
    // The content of the "Open a camera" dialog. Discovery and lookup by identifier block until the timeout: their
    // status is drawn one frame before they run.
    class Picker
    {
    public:
        struct Choice
        {
            Discovered found;
            bool start;
        };

        Picker(milliseconds timeout);

        // Open names the spec of the camera open now. Cancel turns true when the user closes the dialog.
        std::optional<Choice> draw(std::string_view open, bool& cancel);
        void discover();
        // Shown under the list until the next discovery, such as why opening failed.
        void set_message(std::string message);

    private:
        milliseconds timeout_;
        int frames_to_discovery_{1}; // negative when none is due
        int frames_to_find_{-1};
        Discovery found_;
        double took_{0.0}; // seconds
        steady_clock::time_point scanned_at_{};
        std::string message_;
        std::array<char, 128> filter_{};
        std::string transport_; // empty for all
        std::string selected_;  // spec
        std::array<char, 256> identifier_{};
        bool start_{true};
    };
}

#endif
