#ifndef KICKCAM_TOOLS_UI_PICKER_H
#define KICKCAM_TOOLS_UI_PICKER_H

#include <array>
#include <future>
#include <optional>
#include <string>
#include <string_view>

#include "kickcam/Discovery.h"
#include "kickcam/duration.h"

namespace kickcam::ui
{
    // The content of the "Open a camera" dialog. Discovery and lookup by identifier block until the timeout: they run in
    // a task of their own, one at a time, which draw() checks. The destructor waits for a running one.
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
        // Shown under the list until the next refresh, such as why opening failed.
        void set_message(std::string message);

    private:
        struct Scan
        {
            Discovery found;
            steady_clock::time_point ended;
            double took; // seconds
        };

        static Scan scan(milliseconds timeout);

        milliseconds timeout_;
        bool discovery_due_{true};
        std::future<Scan> discovering_;
        std::future<result<Discovered>> finding_;
        bool find_wanted_{false}; // false once the dialog closed: the camera found must not open
        Scan scan_{};
        std::string message_;
        std::array<char, 128> filter_{};
        std::string transport_; // empty for all
        std::string selected_;  // spec
        std::array<char, 256> identifier_{};
        bool start_{true};
    };
}

#endif
