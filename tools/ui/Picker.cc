#include "Picker.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <vector>

#include "imgui.h"

#include "Labels.h"
#include "Theme.h"

namespace kickcam::ui
{
    namespace
    {
        std::string name_with_source(Discovered const& camera)
        {
            std::string name = name_of(camera.info);
            if (not camera.source.empty())
            {
                name = std::format("{} / {}", name, camera.source);
            }
            return name;
        }

        std::string_view brand_of(DeviceInfo const& info)
        {
            if (info.vendor == info.model)
            {
                return {};
            }
            return info.vendor;
        }

        // UVC sources repeat the model: "Integrated Camera - Integrated IR Camera".
        std::string_view source_of(Discovered const& camera)
        {
            std::string_view source = camera.source;
            if (source == camera.info.model)
            {
                return {};
            }
            if (source.starts_with(camera.info.model) and source.substr(camera.info.model.size()).starts_with(" - "))
            {
                source.remove_prefix(camera.info.model.size() + 3);
            }
            return source;
        }

        bool contains(std::string_view text, std::string_view part)
        {
            auto const lower = [](char c) { return std::tolower(static_cast<unsigned char>(c)); };
            return not std::ranges::search(text, part, {}, lower, lower).empty();
        }
    }

    Picker::Picker(milliseconds timeout)
        : timeout_{timeout}
    {
    }

    void Picker::discover()
    {
        frames_to_discovery_ = 1;
    }

    void Picker::set_message(std::string message)
    {
        message_ = std::move(message);
    }

    std::optional<Picker::Choice> Picker::draw(std::string_view open, bool& cancel)
    {
        std::optional<Choice> chosen;
        if (frames_to_discovery_ == 0)
        {
            auto const begun = steady_clock::now();
            found_ = kickcam::discover(timeout_);
            took_ = std::chrono::duration<double>(steady_clock::now() - begun).count();
            message_.clear();
            for (Error const& error : found_.errors)
            {
                if (not message_.empty())
                {
                    message_ += '\n';
                }
                message_ += error.message();
            }
        }
        if (frames_to_discovery_ >= 0)
        {
            --frames_to_discovery_;
        }
        if (frames_to_find_ == 0)
        {
            auto camera = find(identifier_.data(), timeout_);
            if (camera)
            {
                chosen = Choice{*camera, start_};
            }
            else
            {
                message_ = camera.error().message();
            }
        }
        if (frames_to_find_ >= 0)
        {
            --frames_to_find_;
        }
        bool const busy = frames_to_discovery_ >= 0 or frames_to_find_ >= 0;

        ImGui::SetNextItemWidth(scaled(260.0f));
        ImGui::InputTextWithHint("##filter", "Filter by name, address or serial", filter_.data(), filter_.size());
        ImGui::SameLine();
        std::vector<std::string> transports;
        for (Discovered const& camera : found_.cameras)
        {
            std::string const transport = transport_of(camera.spec);
            if (std::ranges::find(transports, transport) == transports.end())
            {
                transports.push_back(transport);
            }
        }
        if (segment("All", transport_.empty(), nullptr, nullptr))
        {
            transport_.clear();
        }
        for (std::string const& transport : transports)
        {
            ImGui::SameLine(0.0f, scaled(2.0f));
            if (segment(transport.c_str(), transport_ == transport, nullptr, nullptr))
            {
                transport_ = transport;
            }
        }

        ImGuiTableFlags const flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersOuter
                                      | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
        bool selected_shown = false;
        if (ImGui::BeginTable("cameras", 7, flags | ImGuiTableFlags_Resizable, ImVec2(0.0f, scaled(280.0f))))
        {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Brand", ImGuiTableColumnFlags_WidthStretch, 0.14f);
            ImGui::TableSetupColumn("Model", ImGuiTableColumnFlags_WidthStretch, 0.20f);
            ImGui::TableSetupColumn("Source", ImGuiTableColumnFlags_WidthStretch, 0.12f);
            ImGui::TableSetupColumn("Transport", ImGuiTableColumnFlags_WidthStretch, 0.12f);
            ImGui::TableSetupColumn("Address", ImGuiTableColumnFlags_WidthStretch, 0.18f);
            ImGui::TableSetupColumn("Serial", ImGuiTableColumnFlags_WidthStretch, 0.13f);
            ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthStretch, 0.11f);
            ImGui::TableHeadersRow();
            for (Discovered const& camera : found_.cameras)
            {
                std::string const name = name_with_source(camera);
                std::string const transport = transport_of(camera.spec);
                std::string_view const filter{filter_.data()};
                bool const matches = filter.empty() or contains(name, filter) or contains(camera.location, filter)
                                     or contains(camera.info.serial, filter) or contains(camera.spec, filter);
                if (not matches or (not transport_.empty() and transport != transport_))
                {
                    continue;
                }
                bool const selected = camera.spec == selected_;
                selected_shown = selected_shown or selected;
                ImGui::TableNextRow();
                ImGui::PushID(camera.spec.c_str());
                ImGui::TableSetColumnIndex(0);
                std::string const brand{brand_of(camera.info)};
                if (ImGui::Selectable(brand.c_str(), selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick))
                {
                    selected_ = camera.spec;
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                    {
                        chosen = Choice{camera, start_};
                    }
                }
                std::string tooltip = name;
                if (not camera.detail.empty())
                {
                    tooltip += "\n" + camera.detail;
                }
                ImGui::SetItemTooltip("%s", tooltip.c_str());
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(camera.info.model.c_str());
                if (camera.spec == open)
                {
                    ImGui::SameLine();
                    pill("open", Tone::idle);
                }
                ImGui::TableSetColumnIndex(2);
                std::string const source{source_of(camera)};
                ImGui::TextUnformatted(source.c_str());
                ImGui::TableSetColumnIndex(3);
                ImGui::TextUnformatted(transport.c_str());
                ImGui::TableSetColumnIndex(4);
                ImGui::TextUnformatted(camera.location.c_str());
                ImGui::TableSetColumnIndex(5);
                ImGui::TextUnformatted(camera.info.serial.c_str());
                ImGui::TableSetColumnIndex(6);
                pill("Available", Tone::ok);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }

        if (busy)
        {
            dot(Tone::busy);
            ImGui::SameLine();
            std::string const text = std::format("Discovering... GigE answers within {} ms", timeout_.count());
            muted(text.c_str());
        }
        else
        {
            std::string const text = std::format("{} cameras found. Discovery took {:.1f} s.", found_.cameras.size(), took_);
            ImGui::AlignTextToFramePadding();
            muted(text.c_str());
        }
        ImGui::SameLine();
        align_right(ImGui::CalcTextSize("Refresh").x + scaled(20.0f));
        char const* refreshing = nullptr;
        if (busy)
        {
            refreshing = "Discovery is running.";
        }
        if (small_button("Refresh", Look::plain, refreshing))
        {
            discover();
        }
        if (not message_.empty())
        {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(vec(colour::BAD), "%s", message_.c_str());
            ImGui::PopTextWrapPos();
        }

        if (advanced("identifier", "Open by identifier"))
        {
            ImGui::SetNextItemWidth(scaled(300.0f));
            ImGui::InputTextWithHint("##identifier", "IP address, serial, /dev/video0, bus/source...", identifier_.data(),
                                     identifier_.size());
            ImGui::SameLine();
            char const* why = nullptr;
            if (identifier_[0] == '\0')
            {
                why = "Type an identifier first.";
            }
            if (small_button("Find and open", Look::plain, why, "The same identifiers as kickcam_dump."))
            {
                frames_to_find_ = 1;
            }
        }

        ImGui::Separator();
        ImGui::Checkbox("Start streaming after opening", &start_);
        ImGui::SameLine();
        align_right(ImGui::CalcTextSize("Cancel").x + ImGui::CalcTextSize("Open").x + scaled(48.0f));
        if (button("Cancel"))
        {
            cancel = true;
        }
        ImGui::SameLine();
        char const* missing = nullptr;
        if (not selected_shown)
        {
            missing = "Select a camera.";
        }
        if (button("Open", Look::primary, missing))
        {
            auto const camera = std::ranges::find(found_.cameras, selected_, &Discovered::spec);
            if (camera != found_.cameras.end())
            {
                chosen = Choice{*camera, start_};
            }
        }
        return chosen;
    }
}
