#include "Settings.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <unordered_set>
#include <utility>

#include "kickcam/Parameters.h"

#include <portable-file-dialogs.h>

#include "Calibration.h"

namespace kickcam::viewer
{
    namespace
    {
        constexpr int MAX_DEPTH = 32;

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
                    return std::format("{} to {}, step {} {}", *min, *max, *inc, integer->unit());
                }
            }
            if (auto const* real = dynamic_cast<genapi::Float const*>(&node))
            {
                auto min = real->min();
                auto max = real->max();
                if (min and max)
                {
                    return std::format("{} to {} {}", *min, *max, real->unit());
                }
            }
            return {};
        }
    }

    void Settings::invalidate()
    {
        stale_ = true;
    }

    bool Settings::load(genapi::NodeMap& features, std::string& message, ui::Display& display)
    {
        bool wrote = false;
        std::ifstream file(file_.data());
        std::string const text{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
        auto parameters = parse_settings(text);
        file_status_.clear();
        if (not file)
        {
            message = std::format("{}: cannot read", file_.data());
        }
        else if (not parameters)
        {
            message = std::format("{}: {}", file_.data(), parameters.error().detail);
        }
        else
        {
            processing::Settings colour = display.settings();
            std::size_t const total = parameters->size();
            if (auto taken = ui::take_colour(*parameters, colour); not taken)
            {
                message = std::format("{}: {}", file_.data(), taken.error().detail);
            }
            else
            {
                std::vector<Error> const errors = write_parameters(features, *parameters);
                display.set_colour(colour.gains, colour.matrix, colour.black_offsets);
                file_status_ = std::format("loaded {} of {} parameters", parameters->size() - errors.size(), parameters->size());
                if (parameters->size() < total)
                {
                    file_status_ += " and the colour calibration";
                }
                if (not errors.empty())
                {
                    message = errors.front().message();
                }
                wrote = true;
            }
        }
        return wrote;
    }

    bool Settings::take_load_request()
    {
        return std::exchange(load_requested_, false);
    }

    void Settings::remember(genapi::NodeMap& features)
    {
        remembered_ = read_parameters(features).settings;
    }

    void Settings::set_file(std::string_view path)
    {
        std::size_t const length = std::min(path.size(), file_.size() - 1);
        std::copy_n(path.data(), length, file_.data());
        file_[length] = '\0';
    }

    Settings::Settings() = default;
    Settings::~Settings() = default;

    void Settings::save(genapi::NodeMap& features, std::string& message, bool locked, ui::Display const& display)
    {
        ParameterSnapshot snapshot = read_parameters(features);
        if (not snapshot.errors.empty())
        {
            file_status_.clear();
            message = std::format("not saved: {}", snapshot.errors.front().message());
            return;
        }
        std::vector<Setting> parameters = std::move(snapshot.settings);
        if (locked)
        {
            // The features locked now read as the values remembered at the start; the others as they are.
            std::vector<Setting> merged = remembered_;
            for (Setting& setting : merged)
            {
                auto current = std::ranges::find(parameters, setting.feature, &Setting::feature);
                if (current != parameters.end())
                {
                    setting.value = current->value;
                }
            }
            for (Setting const& setting : parameters)
            {
                if (std::ranges::find(merged, setting.feature, &Setting::feature) == merged.end())
                {
                    merged.push_back(setting);
                }
            }
            parameters = std::move(merged);
        }
        std::size_t const camera = parameters.size();
        std::vector<Setting> const colour = ui::colour_settings(display.settings());
        parameters.insert(parameters.end(), colour.begin(), colour.end());
        std::ofstream file(file_.data());
        file << format_settings(parameters);
        file.close();
        file_status_ = std::format("saved {} parameters", camera);
        if (not colour.empty())
        {
            file_status_ += " and the colour calibration";
        }
        if (not file)
        {
            file_status_.clear();
            message = std::format("{}: cannot write", file_.data());
        }
    }

    bool Settings::draw_file(genapi::NodeMap& features, std::string& message, bool locked, ui::Display& display)
    {
        bool wrote = false;
        bool save_now = false;
        bool load_now = false;
        // The dialogs run beside the viewer: poll them, the stream goes on.
        if (save_dialog_ and save_dialog_->ready(0))
        {
            std::string const path = save_dialog_->result();
            save_dialog_.reset();
            if (not path.empty())
            {
                set_file(path);
                save_now = true;
            }
        }
        if (open_dialog_ and open_dialog_->ready(0))
        {
            std::vector<std::string> const paths = open_dialog_->result();
            open_dialog_.reset();
            if (not paths.empty())
            {
                set_file(paths.front());
                load_now = true;
            }
        }

        std::vector<std::string> const filters{"Parameter files (*.txt)", "*.txt", "All files", "*"};
        std::string const start = std::filesystem::absolute(file_.data()).string();
        bool const choosing = save_dialog_ != nullptr or open_dialog_ != nullptr;
        bool const dialogs = pfd::settings::available();
        ImGui::InputText("parameter file", file_.data(), file_.size());
        ImGui::BeginDisabled(choosing);
        if (ImGui::Button("Save"))
        {
            save_now = true;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(not dialogs);
        if (ImGui::Button("Save as..."))
        {
            save_dialog_ = std::make_unique<pfd::save_file>("Save the camera parameters", start, filters);
        }
        ImGui::SameLine();
        if (ImGui::Button("Load..."))
        {
            open_dialog_ = std::make_unique<pfd::open_file>("Load camera parameters", start, filters);
        }
        ImGui::EndDisabled();
        if (not dialogs)
        {
            ImGui::SetItemTooltip("No file dialog on this system: on Linux, install kdialog or zenity. Type the path instead.");
        }
        else if (locked)
        {
            ImGui::SetItemTooltip("Stops the acquisition, loads the file, then starts again: the camera locks some parameters while it streams.");
        }
        ImGui::SameLine();
        if (ImGui::Button("Load"))
        {
            load_now = true;
        }
        if (locked)
        {
            ImGui::SetItemTooltip("Stops the acquisition, loads the file, then starts again: the camera locks some parameters while it streams.");
        }
        ImGui::EndDisabled();
        if (not file_status_.empty())
        {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", file_status_.c_str());
        }

        if (save_now)
        {
            save(features, message, locked, display);
        }
        if (load_now and locked)
        {
            load_requested_ = true;
        }
        else if (load_now)
        {
            wrote = load(features, message, display);
        }
        return wrote;
    }

    bool Settings::draw(genapi::NodeMap& features, std::string& message, bool locked, ui::Display& display)
    {
        if (stale_)
        {
            refresh(features);
        }
        bool wrote = draw_file(features, message, locked, display);
        if (ImGui::Button("Refresh"))
        {
            stale_ = true;
        }
        ImGui::SameLine();
        filter_.Draw("filter");
        if (root_ == nullptr)
        {
            ImGui::TextDisabled("the XML has no Root category");
            return wrote;
        }

        ImGui::BeginChild("features");
        ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
        if (filter_.IsActive())
        {
            for (genapi::Node* node : leaves_)
            {
                if (filter_.PassFilter(node->name().c_str()))
                {
                    wrote = draw_feature(*node, message) or wrote;
                }
            }
        }
        else
        {
            wrote = draw_category(*root_, message, 0) or wrote;
        }
        ImGui::PopItemWidth();
        ImGui::EndChild();
        if (wrote)
        {
            stale_ = true;
        }
        return wrote;
    }

    void Settings::refresh(genapi::NodeMap& features)
    {
        stale_ = false;
        values_.clear();
        leaves_.clear();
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
            leaves_.push_back(node);
            read(*node, values_[node]);
        }
    }

    void Settings::read(genapi::Node& node, Value& value)
    {
        value = Value{};
        auto access = node.access();
        if (not access)
        {
            value.text = access.error().message();
            return;
        }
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
        }
    }

    bool Settings::draw_category(genapi::Category const& category, std::string& message, int depth)
    {
        bool wrote = false;
        for (genapi::Node* node : category.features())
        {
            if (auto const* sub = dynamic_cast<genapi::Category const*>(node))
            {
                if (depth < MAX_DEPTH and ImGui::TreeNode(sub->name().c_str()))
                {
                    wrote = draw_category(*sub, message, depth + 1) or wrote;
                    ImGui::TreePop();
                }
                continue;
            }
            wrote = draw_feature(*node, message) or wrote;
        }
        return wrote;
    }

    bool Settings::draw_feature(genapi::Node& node, std::string& message)
    {
        auto found = values_.find(&node);
        if (found == values_.end())
        {
            return false;
        }
        Value& value = found->second;
        char const* name = node.name().c_str();
        result<void> written{};
        bool wrote = false;
        ImGui::PushID(&node);
        if (auto* command = dynamic_cast<genapi::Command*>(&node))
        {
            ImGui::BeginDisabled(not value.writable);
            if (ImGui::Button(name))
            {
                written = command->execute();
                wrote = true;
            }
            ImGui::EndDisabled();
        }
        else if (not value.readable)
        {
            ImGui::TextDisabled("%s: %s", name, value.text.c_str());
        }
        else
        {
            ImGui::BeginDisabled(not value.writable);
            if (auto* boolean = dynamic_cast<genapi::Boolean*>(&node))
            {
                bool on = value.text == "true";
                if (ImGui::Checkbox(name, &on))
                {
                    written = boolean->set(on);
                    wrote = true;
                }
            }
            else if (auto* enumeration = dynamic_cast<genapi::Enumeration*>(&node))
            {
                if (ImGui::BeginCombo(name, value.text.c_str()))
                {
                    for (std::string const& entry : value.entries)
                    {
                        if (ImGui::Selectable(entry.c_str(), entry == value.text))
                        {
                            written = enumeration->set(entry);
                            wrote = true;
                        }
                    }
                    ImGui::EndCombo();
                }
            }
            else
            {
                if (ImGui::InputText(name, value.edited.data(), value.edited.size(), ImGuiInputTextFlags_EnterReturnsTrue))
                {
                    written = genapi::set_from_text(node, value.edited.data());
                    wrote = true;
                }
                if (not value.range.empty())
                {
                    ImGui::SetItemTooltip("%s", value.range.c_str());
                }
            }
            ImGui::EndDisabled();
        }
        ImGui::PopID();
        if (not written)
        {
            message = std::format("{}: {}", name, written.error().message());
        }
        return wrote;
    }
}
