#ifndef KICKCAM_TOOLS_VIEWER_SETTINGS_H
#define KICKCAM_TOOLS_VIEWER_SETTINGS_H

#include <array>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "imgui.h"

#include "Display.h"

#include "kickcam/genapi/NodeMap.h"

namespace kickcam::viewer
{
    // Every feature under Root. Values are read when stale only: each read is a device round trip.
    class Settings
    {
    public:
        // A write failure goes to message. Returns true after a write. Saving and loading the parameter file need an
        // unlocked camera; the file also holds the display's colour calibration.
        bool draw(genapi::NodeMap& features, std::string& message, bool locked, Display& display);

        void invalidate();
        void set_file(std::string_view path);

    private:
        struct Value
        {
            bool readable{false};
            bool writable{false};
            std::string text;  // current value, or why it cannot be read
            std::string range; // bounds and unit of a number
            std::array<char, 256> edited{};
            std::vector<std::string> entries; // available enumeration entries
        };

        void refresh(genapi::NodeMap& features);
        void read(genapi::Node& node, Value& value);
        bool draw_category(genapi::Category const& category, std::string& message, int depth);
        bool draw_feature(genapi::Node& node, std::string& message);
        bool draw_file(genapi::NodeMap& features, std::string& message, bool locked, Display& display);

        std::unordered_map<genapi::Node const*, Value> values_;
        std::vector<genapi::Node*> leaves_; // in tree order, each once
        genapi::Category const* root_{nullptr};
        ImGuiTextFilter filter_;
        std::array<char, 256> file_{};
        std::string file_status_;
        bool stale_{true};
    };
}

#endif
