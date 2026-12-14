#include "Features.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <format>
#include <string_view>
#include <unordered_set>
#include <utility>

#include "imgui.h"

#include "Labels.h"
#include "Theme.h"

namespace kickcam::ui
{
    namespace
    {
        constexpr int MAX_DEPTH = 32;
        constexpr char const* LOCKED = "Streaming locks it: a change stops the stream, applies, then starts it again.";

        char const* access_name(genapi::Access access)
        {
            switch (access)
            {
                case genapi::Access::NI: { return "NI"; }
                case genapi::Access::NA: { return "NA"; }
                case genapi::Access::WO: { return "WO"; }
                case genapi::Access::RO: { return "RO"; }
                case genapi::Access::RW: { return "RW"; }
            }
            return "";
        }

        char const* unreadable(genapi::Access access)
        {
            switch (access)
            {
                case genapi::Access::NI: { return "not implemented"; }
                case genapi::Access::NA: { return "not available"; }
                case genapi::Access::WO: { return "write only"; }
                default:                 { return ""; }
            }
        }

        std::string range_of(genapi::Node const& node)
        {
            if (auto const* integer = dynamic_cast<genapi::Integer const*>(&node))
            {
                auto min = integer->min();
                auto max = integer->max();
                auto inc = integer->inc();
                if (min and max and inc)
                {
                    if (*inc == 1)
                    {
                        return std::format("{} to {} {}", *min, *max, integer->unit());
                    }
                    return std::format("{} to {}, step {} {}", *min, *max, *inc, integer->unit());
                }
            }
            if (auto const* real = dynamic_cast<genapi::Float const*>(&node))
            {
                auto min = real->min();
                auto max = real->max();
                if (min and max)
                {
                    return std::format("{:.6g} to {:.6g} {}", *min, *max, real->unit());
                }
            }
            return {};
        }

        bool contains(std::string_view text, std::string_view part)
        {
            auto const lower = [](char c) { return std::tolower(static_cast<unsigned char>(c)); };
            return not std::ranges::search(text, part, {}, lower, lower).empty();
        }

        bool in(std::span<Setting const> settings, std::string const& feature)
        {
            return std::ranges::find(settings, feature, &Setting::feature) != settings.end();
        }
    }

    std::optional<Setting> Features::take_restart()
    {
        return std::exchange(restart_, std::nullopt);
    }

    void Features::invalidate()
    {
        stale_ = true;
    }

    void Features::refresh(genapi::NodeMap& features)
    {
        stale_ = false;
        read_at_ = steady_clock::now();
        values_.clear();
        root_ = features.get<genapi::Category>("Root");
        if (root_ == nullptr)
        {
            return;
        }
        struct Level
        {
            genapi::Category const* category;
            std::size_t next;
        };
        std::vector<Level> path{{root_, 0}};
        std::unordered_set<genapi::Node const*> seen{root_};
        while (not path.empty())
        {
            Level& level = path.back();
            if (level.next == level.category->features().size())
            {
                path.pop_back();
                continue;
            }
            genapi::Node* node = level.category->features()[level.next];
            ++level.next;
            if (not seen.insert(node).second)
            {
                continue;
            }
            if (auto const* sub = dynamic_cast<genapi::Category const*>(node))
            {
                path.push_back({sub, 0});
                continue;
            }
            read(*node, values_[node]);
        }
    }

    void Features::read(genapi::Node& node, Value& value)
    {
        std::string const error = std::move(value.error);
        value = Value{};
        value.error = error;
        auto access = node.access();
        if (not access)
        {
            value.text = access.error().message();
            return;
        }
        value.access = access_name(*access);
        value.readable = genapi::readable(*access);
        value.writable = genapi::writable(*access);
        if (dynamic_cast<genapi::Command*>(&node) != nullptr)
        {
            return;
        }
        if (dynamic_cast<genapi::Register*>(&node) != nullptr)
        {
            value.readable = false;
            value.text = "register";
            return;
        }
        if (not value.readable)
        {
            value.text = unreadable(*access);
            return;
        }
        auto text = genapi::to_text(node);
        if (not text)
        {
            value.readable = false;
            value.text = text.error().message();
            return;
        }
        value.text = std::move(*text);
        std::size_t const length = std::min(value.text.size(), value.edited.size() - 1);
        std::copy_n(value.text.data(), length, value.edited.data());
        value.range = range_of(node);
        if (auto const* enumeration = dynamic_cast<genapi::Enumeration const*>(&node))
        {
            for (genapi::EnumEntry const* entry : enumeration->entries())
            {
                auto available = entry->access();
                if (available and genapi::readable(*available))
                {
                    value.entries.push_back(entry->name());
                }
            }
            value.range = std::format("{} entries", value.entries.size());
        }
    }

    bool Features::visible(genapi::Node const& node, Shown const& shown) const
    {
        auto const found = values_.find(&node);
        if (found == values_.end())
        {
            return false;
        }
        Value const& value = found->second;
        std::string_view const filter{filter_.data()};
        if (not filter.empty() and not contains(node.name(), filter) and not contains(spaced(node.name()), filter))
        {
            return false;
        }
        bool const locked = shown.streaming and not value.writable and in(shown.remembered, node.name());
        if (writable_only_ and not value.writable and not locked)
        {
            return false;
        }
        if (changed_only_)
        {
            auto const base = std::ranges::find(shown.baseline, node.name(), &Setting::feature);
            return base != shown.baseline.end() and value.readable and base->value != value.text;
        }
        return true;
    }

    int Features::count(genapi::Category const& category, Shown const& shown, int depth) const
    {
        int found = 0;
        for (genapi::Node const* node : category.features())
        {
            if (auto const* sub = dynamic_cast<genapi::Category const*>(node))
            {
                if (depth < MAX_DEPTH)
                {
                    found += count(*sub, shown, depth + 1);
                }
                continue;
            }
            found += static_cast<int>(visible(*node, shown));
        }
        return found;
    }

    bool Features::draw(genapi::NodeMap& features, Log& log, uint64_t generation, bool streaming, std::span<Setting const> remembered,
                        std::span<Setting const> baseline)
    {
        if (generation != generation_)
        {
            generation_ = generation;
            stale_ = true;
        }
        if (stale_)
        {
            refresh(features);
        }
        Shown const shown{streaming, remembered, baseline};

        ImGui::SetNextItemWidth(scaled(260.0f));
        ImGui::InputTextWithHint("##filter", "Filter by name", filter_.data(), filter_.size());
        ImGui::SameLine();
        ImGui::Checkbox("Writable only", &writable_only_);
        ImGui::SameLine();
        ImGui::Checkbox("Changed only", &changed_only_);
        ImGui::SetItemTooltip("Values that differ from the parameter file at the last open, save or load.");
        ImGui::SameLine();
        auto const age = std::chrono::duration_cast<std::chrono::seconds>(steady_clock::now() - read_at_).count();
        std::string const read = std::format("Values read {} s ago", age);
        align_right(ImGui::CalcTextSize(read.c_str()).x + ImGui::CalcTextSize("Refresh").x + scaled(30.0f));
        ImGui::AlignTextToFramePadding();
        muted(read.c_str());
        ImGui::SameLine();
        if (small_button("Refresh", Look::plain, nullptr, "Read every value again: one device round trip each."))
        {
            stale_ = true;
        }

        if (root_ == nullptr)
        {
            note("The camera's XML has no Root category.");
            return false;
        }
        bool wrote = false;
        ImGuiTableFlags const flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY
                                      | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
        if (ImGui::BeginTable("features", 4, flags))
        {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Feature", ImGuiTableColumnFlags_WidthStretch, 0.34f);
            ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 0.30f);
            ImGui::TableSetupColumn("Range", ImGuiTableColumnFlags_WidthStretch, 0.26f);
            ImGui::TableSetupColumn("Access", ImGuiTableColumnFlags_WidthFixed, scaled(70.0f));
            ImGui::TableHeadersRow();
            if (count(*root_, shown, 0) == 0)
            {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                muted("No feature matches. Clear the filter or the toggles.");
            }
            else
            {
                wrote = draw_category(*root_, log, shown, 0);
            }
            ImGui::EndTable();
        }
        return wrote;
    }

    bool Features::draw_category(genapi::Category const& category, Log& log, Shown const& shown, int depth)
    {
        bool wrote = false;
        bool const narrowed = filter_[0] != '\0' or changed_only_;
        for (genapi::Node* node : category.features())
        {
            if (auto const* sub = dynamic_cast<genapi::Category const*>(node))
            {
                int const inside = count(*sub, shown, depth + 1);
                if (depth >= MAX_DEPTH or inside == 0)
                {
                    continue;
                }
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::PushID(sub);
                if (narrowed)
                {
                    ImGui::SetNextItemOpen(true, ImGuiCond_Always);
                }
                std::string const label = std::format("{}  ({})", spaced(sub->name()), inside);
                bool const open = ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_DefaultOpen);
                if (open)
                {
                    wrote = draw_category(*sub, log, shown, depth + 1) or wrote;
                    ImGui::TreePop();
                }
                ImGui::PopID();
                continue;
            }
            if (visible(*node, shown))
            {
                wrote = draw_row(*node, log, shown) or wrote;
            }
        }
        return wrote;
    }

    bool Features::draw_row(genapi::Node& node, Log& log, Shown const& shown)
    {
        Value& value = values_.find(&node)->second;
        bool const locked = shown.streaming and not value.writable and in(shown.remembered, node.name());
        char const* reason = nullptr;
        if (not value.writable and not locked)
        {
            reason = "Not writable now.";
        }
        std::string const& name = node.name();
        result<void> written{};
        std::string done;
        bool wrote = false;
        std::optional<std::string> edited;

        ImGui::TableNextRow();
        ImGui::PushID(&node);
        ImGui::TableSetColumnIndex(0);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(spaced(name).c_str());
        auto const base = std::ranges::find(shown.baseline, name, &Setting::feature);
        if (base != shown.baseline.end() and value.readable and base->value != value.text)
        {
            ImGui::SameLine();
            ImGui::TextColored(vec(colour::WARN), "*");
            ImGui::SetItemTooltip("Changed since the parameter file was loaded or saved: it was %s.", base->value.c_str());
        }
        end_row(name.c_str());

        ImGui::TableSetColumnIndex(1);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (auto* command = dynamic_cast<genapi::Command*>(&node))
        {
            if (small_button("Execute", Look::plain, reason))
            {
                written = command->execute();
                done = "executed";
                wrote = true;
            }
        }
        else if (not value.readable)
        {
            ImGui::TextDisabled("%s", value.text.c_str());
        }
        else if (dynamic_cast<genapi::Boolean*>(&node) != nullptr)
        {
            bool on = value.text == "true";
            begin_greyed(reason);
            if (ImGui::Checkbox("##value", &on))
            {
                edited = "false";
                if (on)
                {
                    edited = "true";
                }
            }
            end_greyed(reason);
        }
        else if (dynamic_cast<genapi::Enumeration*>(&node) != nullptr)
        {
            begin_greyed(reason);
            if (ImGui::BeginCombo("##value", value.text.c_str()))
            {
                for (std::string const& entry : value.entries)
                {
                    if (ImGui::Selectable(entry.c_str(), entry == value.text))
                    {
                        edited = entry;
                    }
                }
                ImGui::EndCombo();
            }
            end_greyed(reason);
        }
        else if (value.writable or locked)
        {
            if (ImGui::InputText("##value", value.edited.data(), value.edited.size(), ImGuiInputTextFlags_EnterReturnsTrue))
            {
                edited = value.edited.data();
            }
            if (not locked)
            {
                ImGui::SetItemTooltip("Type a value, then Enter. Escape restores it.");
            }
        }
        else
        {
            ImGui::TextUnformatted(value.text.c_str());
        }
        if (locked and ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("%s", LOCKED);
        }
        if (edited and locked)
        {
            restart_ = Setting{name, std::move(*edited)};
        }
        else if (edited)
        {
            written = genapi::set_from_text(node, *edited);
            done = std::format("set to {}", *edited);
            wrote = true;
        }
        if (not value.error.empty())
        {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(vec(colour::BAD), "%s", value.error.c_str());
            ImGui::PopTextWrapPos();
        }

        ImGui::TableSetColumnIndex(2);
        ImGui::AlignTextToFramePadding();
        muted(value.range.c_str());

        ImGui::TableSetColumnIndex(3);
        ImGui::AlignTextToFramePadding();
        if (locked)
        {
            pill("locked", Tone::warn);
        }
        else
        {
            pill(value.access, Tone::idle);
        }
        ImGui::PopID();

        if (wrote)
        {
            stale_ = true;
            if (written)
            {
                value.error.clear();
                log.info(std::format("{} {}.", name, done));
            }
            else
            {
                value.error = written.error().message();
                log.error(std::format("{}: {}", name, value.error));
            }
        }
        return wrote and written.has_value();
    }
}
