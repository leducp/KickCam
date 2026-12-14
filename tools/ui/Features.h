#ifndef KICKCAM_TOOLS_UI_FEATURES_H
#define KICKCAM_TOOLS_UI_FEATURES_H

#include <array>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "kickcam/Parameters.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/NodeMap.h"

#include "Log.h"

namespace kickcam::ui
{
    // Every feature under Root in a table. Values are read when stale only: each read is a device round trip.
    class Features
    {
    public:
        // Remembered holds the parameters writable at the last start: those not writable while streaming are locked.
        // Baseline holds the values at the last open, save or load. A new generation re-reads the values. True after a
        // write.
        bool draw(genapi::NodeMap& features, Log& log, uint64_t generation, bool streaming, std::span<Setting const> remembered,
                  std::span<Setting const> baseline);
        void invalidate();
        // An edit of a feature streaming locks, for Session::restart_with().
        std::optional<Setting> take_restart();

    private:
        struct Value
        {
            bool readable{false};
            bool writable{false};
            char const* access{""};
            std::string text;  // current value, or why it cannot be read
            std::string range; // bounds and unit of a number
            std::array<char, 256> edited{};
            std::vector<std::string> entries; // available enumeration entries
            std::string error;                // of the last write
        };

        struct Shown
        {
            bool streaming;
            std::span<Setting const> remembered;
            std::span<Setting const> baseline;
        };

        void refresh(genapi::NodeMap& features);
        void read(genapi::Node& node, Value& value);
        bool visible(genapi::Node const& node, Shown const& shown) const;
        int count(genapi::Category const& category, Shown const& shown, int depth) const;
        bool draw_category(genapi::Category const& category, Log& log, Shown const& shown, int depth);
        bool draw_row(genapi::Node& node, Log& log, Shown const& shown);

        std::unordered_map<genapi::Node const*, Value> values_;
        genapi::Category const* root_{nullptr};
        std::array<char, 128> filter_{};
        bool writable_only_{false};
        bool changed_only_{false};
        std::optional<Setting> restart_;
        bool stale_{true};
        uint64_t generation_{0};
        steady_clock::time_point read_at_{};
    };
}

#endif
