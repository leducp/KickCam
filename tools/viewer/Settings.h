#ifndef KICKCAM_TOOLS_VIEWER_SETTINGS_H
#define KICKCAM_TOOLS_VIEWER_SETTINGS_H

#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "imgui.h"

#include "kickcam/Parameters.h"

#include "Display.h"

#include "kickcam/genapi/NodeMap.h"

namespace pfd
{
    class open_file;
    class save_file;
}

namespace kickcam::viewer
{
    // Every feature under Root. Values are read when stale only: each read is a device round trip.
    class Settings
    {
    public:
        Settings();
        ~Settings();

        // A write failure goes to message. Returns true after a write. The parameter file also holds the display's colour
        // calibration. Loading it needs an unlocked camera.
        bool draw(genapi::NodeMap& features, std::string& message, bool locked, ui::Display& display);

        void invalidate();
        void set_file(std::string_view path);

        // Call before a start: a camera locks some parameters while streaming, and Save then writes these values.
        void remember(genapi::NodeMap& features);

        // Loads the parameter file into an unlocked camera and the display. Returns true after a write.
        bool load(genapi::NodeMap& features, std::string& message, ui::Display& display);

        // True once after Load was pressed on a locked camera: stop it, load(), then start it again.
        bool take_load_request();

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
        bool draw_file(genapi::NodeMap& features, std::string& message, bool locked, ui::Display& display);
        void save(genapi::NodeMap& features, std::string& message, bool locked, ui::Display const& display);

        std::unordered_map<genapi::Node const*, Value> values_;
        std::vector<genapi::Node*> leaves_; // in tree order, each once
        genapi::Category const* root_{nullptr};
        ImGuiTextFilter filter_;
        std::array<char, 256> file_{};
        std::string file_status_;
        std::vector<Setting> remembered_; // at the last start
        bool load_requested_{false};
        std::unique_ptr<pfd::save_file> save_dialog_;
        std::unique_ptr<pfd::open_file> open_dialog_;
        bool stale_{true};
    };
}

#endif
