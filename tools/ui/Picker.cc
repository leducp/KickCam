#include "Picker.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <future>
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

        template<typename T>
        bool ready(std::future<T> const& task)
        {
            return task.valid() and task.wait_for(0s) == std::future_status::ready;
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
        discovery_due_ = true;
        message_.clear();
    }

    void Picker::set_message(std::string message)
    {
        message_ = std::move(message);
    }

    Picker::Scan Picker::scan(milliseconds timeout)
    {
        auto const begun = steady_clock::now();
        Scan scan{.found = kickcam::discover(timeout), .ended = steady_clock::now(), .took = 0.0};
        scan.took = std::chrono::duration<double>(scan.ended - begun).count();
        scan.found.cameras.push_back(fake_camera());
        return scan;
    }

    std::optional<Picker::Choice> Picker::draw(std::string_view open, bool& cancel)
    {
        std::optional<Choice> chosen;
        if (discovery_due_)
        {
            discovery_due_ = false;
            discovering_ = std::async(std::launch::async, scan, timeout_);
        }
        if (ready(discovering_))
        {
            scan_ = discovering_.get();
            // Only the first list: a selected camera that disappears must not hand its selection to another.
            if (selected_.empty())
            {
                selected_ = open;
            }
            if (selected_.empty())
            {
                selected_ = scan_.found.cameras.front().spec;
            }
            for (Error const& error : scan_.found.errors)
            {
                if (not message_.empty())
                {
                    message_ += '\n';
                }
                message_ += error.message();
            }
        }
        if (ready(finding_))
        {
            auto camera = finding_.get();
            if (find_wanted_ and camera)
            {
                chosen = Choice{*camera, start_};
                selected_ = camera->spec;
            }
            else if (find_wanted_)
            {
                message_ = camera.error().message();
            }
        }
        char const* busy = nullptr;
        if (discovering_.valid())
        {
            busy = "Discovery is running.";
        }
        else if (finding_.valid())
        {
            busy = "Looking for the camera.";
        }

        ImGui::SetNextItemWidth(scaled(260.0f));
        ImGui::InputTextWithHint("##filter", "Filter by name, address or serial", filter_.data(), filter_.size());
        ImGui::SameLine();
        std::vector<std::string> transports;
        for (Discovered const& camera : scan_.found.cameras)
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
        // Not resizable: the columns then follow their text as cameras appear.
        if (ImGui::BeginTable("cameras", 6, flags, ImVec2(0.0f, scaled(280.0f))))
        {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Brand", ImGuiTableColumnFlags_WidthStretch, 0.4f);
            ImGui::TableSetupColumn("Model", ImGuiTableColumnFlags_WidthStretch, 0.6f);
            for (char const* fitted : {"Source", "Transport", "Address", "Serial"})
            {
                ImGui::TableSetupColumn(fitted, ImGuiTableColumnFlags_WidthFixed);
            }
            ImGui::TableHeadersRow();
            for (Discovered const& camera : scan_.found.cameras)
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
                ImGui::PushStyleColor(ImGuiCol_Header, colour::SELECTED);
                bool const clicked = ImGui::Selectable(brand.c_str(), selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick);
                ImGui::PopStyleColor();
                if (clicked)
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
                ImGui::PopID();
            }
            ImGui::EndTable();
        }

        ImGui::AlignTextToFramePadding();
        if (discovering_.valid())
        {
            std::string const text = std::format("Discovering... GigE answers within {} ms", timeout_.count());
            ImGui::TextColored(vec(colour::ACCENT), "%s", text.c_str());
        }
        else if (finding_.valid())
        {
            ImGui::TextColored(vec(colour::ACCENT), "Looking for the camera...");
        }
        else
        {
            auto const age = std::chrono::duration_cast<std::chrono::seconds>(steady_clock::now() - scan_.ended).count();
            std::string const text = std::format("{} cameras found {} s ago, and the fake camera. Discovery took {:.1f} s.",
                                                 scan_.found.cameras.size() - 1, age, scan_.took);
            muted(text.c_str());
        }
        ImGui::SameLine();
        align_right(ImGui::CalcTextSize("Refresh").x + scaled(20.0f));
        if (small_button("Refresh", Look::plain, busy))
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
            char const* why = busy;
            if (identifier_[0] == '\0')
            {
                why = "Type an identifier first.";
            }
            if (small_button("Find and open", Look::plain, why, "The same identifiers as kickcam_dump."))
            {
                message_.clear();
                find_wanted_ = true;
                finding_ = std::async(std::launch::async, kickcam::find, std::string{identifier_.data()}, timeout_);
            }
        }

        ImGui::Separator();
        checkbox("Start streaming after opening", &start_);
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
            auto const camera = std::ranges::find(scan_.found.cameras, selected_, &Discovered::spec);
            if (camera != scan_.found.cameras.end())
            {
                chosen = Choice{*camera, start_};
            }
        }
        if (cancel or chosen)
        {
            find_wanted_ = false;
        }
        return chosen;
    }
}
