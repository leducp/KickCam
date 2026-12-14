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
#include "Session.h"

namespace kickcam::ui
{
    // Every feature under Root in a table, each once, under the first category that lists it. Values are read when
    // stale only: each read is a device round trip.
    class Features
    {
    public:
        // Edits the session would restart for go through Session::restart_with(), and acquisition commands through its
        // start and stop. Re-reads the values after Session::refresh_all(). True after a write.
        bool draw(Session& session, Log& log);
        void invalidate();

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

        void refresh(genapi::NodeMap& features);
        void read(genapi::Node& node, Value& value);
        bool locked(Session const& session, genapi::Node const& node, Value const& value) const;
        bool visible(Session const& session, genapi::Node const& node) const;
        std::size_t count(Session const& session, genapi::Category const& category, int depth);
        bool draw_category(Session& session, genapi::Category const& category, Log& log, int depth);
        bool draw_row(Session& session, genapi::Node& node, Log& log);

        std::unordered_map<genapi::Node const*, Value> values_;
        genapi::Category const* root_{nullptr};
        // Each category's features and subcategories not listed earlier: a tree, even when categories share children.
        std::unordered_map<genapi::Category const*, std::vector<genapi::Node*>> children_;
        std::unordered_map<genapi::Category const*, std::size_t> counts_; // visible rows, for this draw
        std::array<char, 128> filter_{};
        bool writable_only_{false};
        bool changed_only_{false};
        bool stale_{true};
        uint64_t generation_{0};
        steady_clock::time_point read_at_{};
    };
}

#endif
