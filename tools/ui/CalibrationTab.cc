#include <algorithm>
#include <array>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <format>

#include "imgui.h"

#include "kickcam/Parameters.h"
#include "kickcam/genapi/NodeMap.h"

#include "App.h"
#include "Checks.h"
#include "Results.h"
#include "Theme.h"

namespace kickcam::ui
{
    namespace
    {
        constexpr std::array<Choice<Compare>, 3> RESULT_COMPARE{{
            {Compare::calibrated, "After"},
            {Compare::split, "Split", "Drag the line on the image."},
            {Compare::uncalibrated, "Before"},
        }};

        ImU32 srgb(std::array<uint8_t, 3> const& rgb, int alpha = 255)
        {
            return IM_COL32(rgb[0], rgb[1], rgb[2], alpha);
        }

        ImU32 state_colour(State state)
        {
            switch (state)
            {
                case State::ok:     { return colour::OK; }
                case State::warn:   { return colour::WARN; }
                case State::bad:    { return colour::BAD; }
                case State::wait:   { return colour::DIM; }
                case State::absent: { return colour::PANEL3; }
                case State::manual: { return colour::ACCENT2; }
            }
            return colour::DIM;
        }

        void check_mark(ImDrawList* drawing, ImVec2 centre, float radius, ImU32 ink)
        {
            std::array const points{ImVec2(centre.x - radius * 0.45f, centre.y), ImVec2(centre.x - radius * 0.1f, centre.y + radius * 0.35f),
                                    ImVec2(centre.x + radius * 0.5f, centre.y - radius * 0.35f)};
            drawing->AddPolyline(points.data(), static_cast<int>(points.size()), ink, ImDrawFlags_None, scaled(2.0f));
        }

        void state_mark(State state)
        {
            float const radius = scaled(9.0f);
            ImVec2 const at = ImGui::GetCursorScreenPos();
            ImVec2 const centre(at.x + radius, at.y + radius);
            ImDrawList* drawing = ImGui::GetWindowDrawList();
            drawing->AddCircleFilled(centre, radius, state_colour(state));
            ImU32 const ink = IM_COL32(13, 15, 18, 255);
            char const* mark = "";
            switch (state)
            {
                case State::ok:     { check_mark(drawing, centre, radius, ink); break; }
                case State::warn:   { mark = "!"; break; }
                case State::bad:    { mark = "!"; break; }
                case State::wait:   { mark = "."; break; }
                case State::absent: { mark = "-"; break; }
                case State::manual: { mark = "?"; break; }
            }
            ImVec2 const size = ImGui::CalcTextSize(mark);
            ImU32 text = ink;
            if (state == State::absent)
            {
                text = colour::MUTED;
            }
            drawing->AddText(ImVec2(centre.x - size.x / 2.0f, centre.y - size.y / 2.0f), text, mark);
            ImGui::Dummy(ImVec2(2.0f * radius, 2.0f * radius));
        }

        // A line of a checklist: its state, what it checks and what it found, then an optional action.
        bool check_item(State state, char const* title, std::string const& detail, char const* genicam = nullptr,
                        char const* action = nullptr, char const* reason = nullptr, int lines = 2, float action_width = 0.0f)
        {
            ImGui::PushID(title);
            begin_box(Tone::idle);
            state_mark(state);
            ImGui::SameLine();
            ImGui::BeginGroup();
            ImGui::TextUnformatted(title);
            end_row(genicam);
            fixed_text(detail.c_str(), lines);
            bool clicked = false;
            if (action != nullptr)
            {
                clicked = small_button(action, Look::plain, reason, nullptr, action_width);
            }
            ImGui::EndGroup();
            end_box();
            ImGui::PopID();
            return clicked;
        }

        void draw_chart(ImDrawList* drawing, Target target, ImVec2 min, ImVec2 max)
        {
            float const width = max.x - min.x;
            float const height = max.y - min.y;
            auto grid = [&](ImVec2 origin, float pitch)
            {
                for (std::size_t patch = 0; patch < processing::PATCHES; ++patch)
                {
                    float const x = origin.x + static_cast<float>(patch % 6) * pitch;
                    float const y = origin.y + static_cast<float>(patch / 6) * pitch;
                    drawing->AddRectFilled(ImVec2(x, y), ImVec2(x + pitch * 0.84f, y + pitch * 0.84f), srgb(processing::CHECKER_SRGB[patch]));
                }
            };
            drawing->AddRectFilled(min, max, IM_COL32(32, 37, 43, 255), scaled(4.0f));
            switch (target)
            {
                case Target::classic:
                {
                    float const pitch = std::min(width * 0.6f / 6.0f, height * 0.8f / 4.0f);
                    ImVec2 const origin(min.x + (width - 6.0f * pitch) / 2.0f, min.y + (height - 4.0f * pitch) / 2.0f);
                    drawing->AddRectFilled(ImVec2(origin.x - pitch * 0.3f, origin.y - pitch * 0.3f),
                                           ImVec2(origin.x + 6.0f * pitch + pitch * 0.15f, origin.y + 4.0f * pitch + pitch * 0.15f),
                                           IM_COL32(29, 29, 29, 255), scaled(2.0f));
                    grid(origin, pitch);
                    break;
                }
                case Target::mini:
                {
                    float const pitch = std::min(width * 0.3f / 6.0f, height * 0.45f / 4.0f);
                    ImVec2 const origin(min.x + (width - 6.0f * pitch) / 2.0f, min.y + (height - 4.0f * pitch) / 2.0f);
                    drawing->AddRectFilled(ImVec2(origin.x - pitch * 0.3f, origin.y - pitch * 0.3f),
                                           ImVec2(origin.x + 6.0f * pitch + pitch * 0.15f, origin.y + 4.0f * pitch + pitch * 0.15f),
                                           IM_COL32(29, 29, 29, 255), scaled(2.0f));
                    grid(origin, pitch);
                    break;
                }
                case Target::passport:
                {
                    float const half = width / 2.0f;
                    drawing->AddRectFilled(ImVec2(min.x + width * 0.05f, min.y + height * 0.1f), ImVec2(min.x + half - width * 0.02f, max.y - height * 0.1f),
                                           IM_COL32(128, 128, 128, 255), scaled(2.0f));
                    float const pitch = std::min(half * 0.8f / 6.0f, height * 0.75f / 4.0f);
                    grid(ImVec2(min.x + half + (half - 6.0f * pitch) / 2.0f, min.y + (height - 4.0f * pitch) / 2.0f), pitch);
                    break;
                }
                case Target::printed:
                {
                    float const pitch = std::min(width * 0.5f / 6.0f, height * 0.7f / 4.0f);
                    ImVec2 const origin(min.x + (width - 6.0f * pitch) / 2.0f, min.y + (height - 4.0f * pitch) / 2.0f);
                    drawing->AddRectFilled(ImVec2(origin.x - pitch * 0.6f, min.y + height * 0.05f),
                                           ImVec2(origin.x + 6.0f * pitch + pitch * 0.45f, max.y - height * 0.05f), IM_COL32(244, 244, 240, 255));
                    grid(origin, pitch);
                    break;
                }
            }
        }

        void draw_framing(float width)
        {
            float const unit = width / 380.0f;
            float const height = 170.0f * unit;
            ImVec2 const at = ImGui::GetCursorScreenPos();
            ImDrawList* drawing = ImGui::GetWindowDrawList();
            auto p = [&](float x, float y) { return ImVec2(at.x + x * unit, at.y + y * unit); };
            drawing->AddRectFilled(at, ImVec2(at.x + width, at.y + height), IM_COL32(32, 37, 43, 255), scaled(6.0f));
            drawing->AddText(p(16, 4), colour::ACCENT, "image");
            drawing->AddRect(p(16, 20), p(176, 140), colour::ACCENT, 0.0f, 0, scaled(1.0f));
            drawing->AddText(p(46, 34), colour::INK, "dark skin");
            drawing->AddRectFilled(p(46, 50), p(146, 120), IM_COL32(29, 29, 29, 255));
            for (std::size_t patch = 0; patch < processing::PATCHES; ++patch)
            {
                float const x = 52.0f + static_cast<float>(patch % 6) * 15.0f;
                float const y = 56.0f + static_cast<float>(patch / 6) * 15.0f;
                drawing->AddRectFilled(p(x, y), p(x + 13.0f, y + 13.0f), srgb(processing::CHECKER_SRGB[patch]));
            }
            drawing->AddText(p(28, 123), colour::MUTED, "30 to 70% of width");
            drawing->AddRectFilled(p(196, 18), p(224, 34), colour::WARN, scaled(2.0f));
            drawing->AddLine(p(200, 36), p(150, 62), colour::WARN, scaled(1.0f));
            drawing->AddText(p(232, 19), colour::WARN, "light at 45");
            drawing->AddText(p(196, 72), colour::OK, "matte chart, no glare");
            drawing->AddText(p(196, 90), colour::OK, "one light, no daylight");
            drawing->AddRectFilled(p(66, 146), p(126, 166), IM_COL32(58, 64, 72, 255), scaled(3.0f));
            drawing->AddCircleFilled(p(96, 156), 7.0f * unit, IM_COL32(17, 17, 17, 255));
            drawing->AddText(p(134, 149), colour::MUTED, "camera square to the chart");
            ImGui::Dummy(ImVec2(width, height));
        }

        std::string text_of(genapi::NodeMap& features, char const* name)
        {
            genapi::Node* node = features.get(name);
            if (node == nullptr)
            {
                return {};
            }
            auto access = node->access();
            if (not access or not genapi::readable(*access))
            {
                return {};
            }
            return genapi::to_text(*node).value_or(std::string{});
        }
    }

    ImU32 grade_colour(Grade grade)
    {
        switch (grade)
        {
            case Grade::invisible: { return colour::INVISIBLE; }
            case Grade::good:      { return colour::GOOD; }
            case Grade::visible:   { return colour::VISIBLE; }
            case Grade::poor:      { return colour::POOR; }
        }
        return colour::MUTED;
    }

    void App::open_calibration()
    {
        if (not session_)
        {
            return;
        }
        if (wizard_.step() == Step::save and wizard_saved_)
        {
            wizard_.restart();
            wizard_saved_ = false;
        }
        calibration_open_ = true;
        select_tab_ = Tab::calibration;
    }

    void App::request_close_calibration()
    {
        if (not wizard_.fitted() and not prepared_.empty())
        {
            modal_ = Modal::leave;
            return;
        }
        close_calibration(false);
    }

    void App::close_calibration(bool restore)
    {
        if (session_)
        {
            session_->cancel_measuring();
        }
        if (restore and session_)
        {
            std::string restored;
            for (Setting const& setting : prepared_)
            {
                if (session_->write_text(setting.feature, setting.value))
                {
                    if (not restored.empty())
                    {
                        restored += ", ";
                    }
                    restored += setting.feature;
                }
            }
            if (not restored.empty())
            {
                log_.info(std::format("Camera settings restored: {}.", restored));
            }
        }
        prepared_.clear();
        if (calibration_open_ and tab_ == Tab::calibration)
        {
            select_tab_ = Tab::live;
        }
        calibration_open_ = false;
        wizard_.restart();
        wizard_saved_ = false;
        balancing_ = Balancing::waiting;
        card_balanced_ = false;
        measure_started_ = false;
    }

    void App::go(Step step)
    {
        if (session_ and step != Step::measure)
        {
            session_->cancel_measuring();
        }
        wizard_.go(step);
        step_values_stale_ = true;
        if (step == Step::exposure)
        {
            balancing_ = Balancing::waiting;
            card_balanced_ = false;
        }
    }

    void App::next_step()
    {
        wizard_.next();
        step_values_stale_ = true;
        if (wizard_.step() == Step::exposure)
        {
            balancing_ = Balancing::waiting;
            card_balanced_ = false;
        }
    }

    void App::read_step_values()
    {
        if (session_->refreshes() != step_values_generation_)
        {
            step_values_generation_ = session_->refreshes();
            step_values_stale_ = true;
        }
        if (not step_values_stale_)
        {
            return;
        }
        step_values_stale_ = false;
        prepared_now_.clear();
        relies_.clear();
        if (wizard_.step() == Step::camera)
        {
            for (std::string_view name : PREPARED)
            {
                FeatureText text{std::string{name}, std::nullopt, false, false};
                genapi::Node* node = session_->features().get(text.feature);
                if (node != nullptr)
                {
                    text.integer = dynamic_cast<genapi::Integer*>(node) != nullptr;
                    auto access = node->access();
                    if (access and genapi::readable(*access))
                    {
                        if (auto value = genapi::to_text(*node))
                        {
                            text.text = *value;
                            text.writable = genapi::writable(*access);
                        }
                    }
                }
                prepared_now_.push_back(std::move(text));
            }
        }
        if (wizard_.step() == Step::save)
        {
            for (char const* feature : {"Gamma", "Contrast", "ExposureTime", "Gain"})
            {
                std::string const value = text_of(session_->features(), feature);
                if (not value.empty())
                {
                    relies_ += std::format("{} {}   ", feature, value);
                }
            }
        }
    }

    void App::fix(std::string const& feature, std::string const& value)
    {
        if (std::ranges::find(prepared_, feature, &Setting::feature) == prepared_.end())
        {
            std::string const original = text_of(session_->features(), feature.c_str());
            if (not original.empty())
            {
                prepared_.push_back({feature, original});
            }
        }
        if (session_->write_text(feature, value))
        {
            log_.info(std::format("{} set to {}.", feature, value));
        }
        step_values_stale_ = true;
    }

    char const* App::camera_auto() const
    {
        if (session_->exposure_owner() == Owner::camera)
        {
            return "Turn off camera auto exposure: it changes the exposure between frames.";
        }
        Feature const& gain = session_->feature("GainAuto");
        if (gain.readable and gain.entry != "Off")
        {
            return "Turn off camera auto gain: it changes the gain between frames.";
        }
        if (session_->balance_owner() == Owner::camera)
        {
            return "Turn off camera auto white balance: it changes the gains between frames.";
        }
        return nullptr;
    }

    void App::calibration_tab()
    {
        if (not session_)
        {
            empty_view();
            return;
        }
        read_step_values();
        stepper();
        float width = scaled(420.0f);
        if (wizard_.step() == Step::results)
        {
            width = scaled(570.0f);
        }
        width = std::min(width, ImGui::GetContentRegionAvail().x * 0.6f);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, colour::PANEL);
        ImGui::BeginChild("wizard_left", ImVec2(width, 0.0f), ImGuiChildFlags_Borders);
        float const footer = ImGui::GetFrameHeight() + scaled(20.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(scaled(16.0f), scaled(14.0f)));
        ImGui::BeginChild("wizard_content", ImVec2(0.0f, -footer), ImGuiChildFlags_AlwaysUseWindowPadding);
        Footer next;
        switch (wizard_.step())
        {
            case Step::target:   { next = target_step(); break; }
            case Step::print:    { next = print_step(); break; }
            case Step::camera:   { next = camera_step(); break; }
            case Step::frame:    { next = frame_step(); break; }
            case Step::exposure: { next = exposure_step(); break; }
            case Step::measure:  { next = measure_step(); break; }
            case Step::results:  { next = results_step(); break; }
            case Step::save:     { next = save_step(); break; }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();

        ImGui::PushStyleColor(ImGuiCol_ChildBg, colour::PANEL2);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(scaled(16.0f), scaled(10.0f)));
        ImGui::BeginChild("wizard_footer", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
        if (wizard_.index() > 0)
        {
            if (button("Back"))
            {
                go(steps(wizard_.target())[wizard_.index() - 1]);
            }
            ImGui::SameLine();
        }
        float const padding = 2.0f * ImGui::GetStyle().FramePadding.x;
        float const next_width = std::max(ImGui::CalcTextSize(next.next).x, ImGui::CalcTextSize("Continue anyway").x) + padding;
        float buttons = next_width;
        float extra_width = 0.0f;
        if (next.extra != nullptr)
        {
            extra_width = ImGui::CalcTextSize(next.extra).x + padding;
            buttons += extra_width + ImGui::GetStyle().ItemSpacing.x;
        }
        float const why = ImGui::CalcTextSize(next.why).x;
        align_right(buttons + why + ImGui::GetStyle().ItemSpacing.x);
        ImGui::AlignTextToFramePadding();
        muted(next.why);
        ImGui::SameLine();
        if (next.extra != nullptr)
        {
            if (button(next.extra, Look::plain, nullptr, nullptr, extra_width) and next.on_extra)
            {
                next.on_extra();
            }
            ImGui::SameLine();
        }
        if (button(next.next, next.look, next.reason, nullptr, next_width))
        {
            if (next.on_next)
            {
                next.on_next();
            }
            else
            {
                next_step();
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        ImGui::EndChild();
        ImGui::PopStyleColor();

        ImGui::SameLine(0.0f, 0.0f);
        ImGui::BeginChild("wizard_view", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        wizard_view();
        ImGui::EndChild();
    }

    void App::stepper()
    {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, colour::BAR);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(scaled(8.0f), scaled(6.0f)));
        ImGui::BeginChild("stepper", ImVec2(0.0f, ImGui::GetFrameHeight() + scaled(14.0f)), ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        std::vector<Step> const all = steps(wizard_.target());
        ImDrawList* drawing = ImGui::GetWindowDrawList();
        for (std::size_t i = 0; i < all.size(); ++i)
        {
            Step const step = all[i];
            if (i > 0)
            {
                ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(vec(colour::DIM), ">");
                ImGui::SameLine();
            }
            bool const current = step == wizard_.step();
            bool const passed = wizard_.passed(step);
            bool const reachable = wizard_.reachable(step);
            float const radius = scaled(10.0f);
            char const* label = short_name(step);
            ImVec2 const text = ImGui::CalcTextSize(label);
            ImVec2 const size(scaled(8.0f) + 2.0f * radius + scaled(8.0f) + text.x + scaled(8.0f), ImGui::GetFrameHeight());
            ImVec2 const at = ImGui::GetCursorScreenPos();
            ImGui::PushID(static_cast<int>(i));
            ImGui::BeginDisabled(not reachable);
            if (ImGui::InvisibleButton("##step", size))
            {
                go(step);
            }
            ImGui::EndDisabled();
            bool const hovered = ImGui::IsItemHovered() and reachable;
            ImGui::PopID();
            if (current or hovered)
            {
                drawing->AddRectFilled(at, ImVec2(at.x + size.x, at.y + size.y), colour::PANEL3, scaled(6.0f));
            }
            ImVec2 const centre(at.x + scaled(8.0f) + radius, at.y + size.y / 2.0f);
            ImU32 ink = colour::MUTED;
            if (current or hovered)
            {
                ink = colour::INK;
            }
            if (not reachable)
            {
                ink = colour::DIM;
            }
            if (passed)
            {
                drawing->AddCircleFilled(centre, radius, IM_COL32(31, 107, 69, 255));
                check_mark(drawing, centre, radius, IM_COL32(255, 255, 255, 255));
            }
            else
            {
                ImU32 ring = colour::LINE;
                ImU32 number_ink = ink;
                if (current)
                {
                    ring = colour::ACCENT;
                    number_ink = colour::ACCENT;
                }
                drawing->AddCircle(centre, radius, ring, 0, scaled(1.0f));
                std::string const number = std::format("{}", i + 1);
                ImVec2 const number_size = ImGui::CalcTextSize(number.c_str());
                drawing->AddText(ImVec2(centre.x - number_size.x / 2.0f, centre.y - number_size.y / 2.0f), number_ink, number.c_str());
            }
            drawing->AddText(ImVec2(centre.x + radius + scaled(8.0f), at.y + (size.y - text.y) / 2.0f), ink, label);
        }
        char const* target = info(wizard_.target()).name;
        ImGui::SameLine();
        align_right(ImGui::CalcTextSize(target).x + scaled(8.0f));
        ImGui::AlignTextToFramePadding();
        muted(target);
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    }

    App::Footer App::target_step()
    {
        heading("Choose the target");
        note("Which chart do you have? The next steps adapt to it.");
        ImGui::Spacing();
        float const gap = ImGui::GetStyle().ItemSpacing.x;
        float const width = (ImGui::GetContentRegionAvail().x - gap) / 2.0f;
        float const padding = scaled(10.0f);
        float const wrap = width - 2.0f * padding;
        float const text_top = padding + scaled(78.0f);
        ImFont* font = ImGui::GetFont();
        float const size = ImGui::GetFontSize();
        auto height_of = [&](std::string const& text) { return ImGui::CalcTextSize(text.c_str(), nullptr, false, wrap).y + scaled(2.0f); };
        auto where = [](TargetInfo const& about) { return std::format("{}, {}", about.maker, about.size); };
        float height = 0.0f;
        for (Target target : TARGETS)
        {
            TargetInfo const& about = info(target);
            height = std::max(height, text_top + height_of(about.name) + height_of(where(about)) + height_of(about.note) + padding);
        }
        ImDrawList* drawing = ImGui::GetWindowDrawList();
        for (std::size_t i = 0; i < TARGETS.size(); ++i)
        {
            Target const target = TARGETS[i];
            TargetInfo const& about = info(target);
            if (i % 2 == 1)
            {
                ImGui::SameLine();
            }
            ImVec2 const at = ImGui::GetCursorScreenPos();
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::InvisibleButton("##target", ImVec2(width, height)))
            {
                wizard_.set_target(target);
            }
            bool const hovered = ImGui::IsItemHovered();
            ImGui::PopID();
            bool const selected = wizard_.target() == target;
            ImVec2 const end(at.x + width, at.y + height);
            drawing->AddRectFilled(at, end, colour::PANEL2, scaled(8.0f));
            ImU32 border = colour::LINE;
            float thickness = 1.0f;
            if (hovered)
            {
                border = IM_COL32(74, 83, 94, 255);
            }
            if (selected)
            {
                border = colour::ACCENT;
                thickness = scaled(2.0f);
            }
            drawing->AddRect(at, end, border, scaled(8.0f), 0, thickness);
            draw_chart(drawing, target, ImVec2(at.x + padding, at.y + padding), ImVec2(end.x - padding, at.y + padding + scaled(70.0f)));
            float y = at.y + text_top;
            auto line = [&](std::string const& text, ImU32 ink)
            {
                drawing->AddText(font, size, ImVec2(at.x + padding, y), ink, text.c_str(), nullptr, wrap);
                y += height_of(text);
            };
            line(about.name, colour::INK);
            line(where(about), colour::MUTED);
            line(about.note, colour::MUTED);
        }
        if (wizard_.target() == Target::passport)
        {
            ImGui::Spacing();
            info("With the Passport, you can set white balance on its grey card or on the chart's own grey patch. You choose at the "
                 "Exposure step.");
        }
        Footer next;
        next.reason = calibrate_reason();
        return next;
    }

    App::Footer App::print_step()
    {
        heading("Print the chart");
        note("A printed chart works, but a printer is not a colour reference. KickCam fits to the colours the chart should have; your "
             "print will be off by a few units.");
        ImGui::Spacing();
        check_item(State::ok, "Print at 100%", "No \"fit to page\". Matte paper, best quality, colour management off.");
        check_item(State::ok, "Let it dry for an hour", "Inkjet colours shift while drying.");
        check_item(State::ok, "Mount it flat", "Glue it on card: a curled sheet catches glare.");
        ImGui::Spacing();
        if (button("Save chart as SVG...", Look::plain, nullptr, "An A4 page: print it from a browser or an image viewer at 100%."))
        {
            choose_file(Purpose::chart);
        }
        note("Expect an average error of 3 to 6 at best with a home print.");
        return {};
    }

    App::Footer App::camera_step()
    {
        heading("Prepare the camera");
        note("Some camera settings bend colours before KickCam sees them. KickCam checks them and fixes them in one click. They are "
             "saved with the calibration, which stays valid only with them.");
        ImGui::Spacing();
        std::vector<CameraCheck> const checks = camera_checks(prepared_now_);
        int to_fix = 0;
        for (CameraCheck const& check : checks)
        {
            to_fix += static_cast<int>(check.state == State::warn and check.writable);
        }
        std::string const all = std::format("Fix all ({})", to_fix);
        char const* all_reason = nullptr;
        if (to_fix == 0)
        {
            all_reason = "Nothing to fix.";
        }
        float const all_width = ImGui::CalcTextSize("Fix all (99)").x + 2.0f * ImGui::GetStyle().FramePadding.x;
        if (button(all.c_str(), Look::primary, all_reason, nullptr, all_width))
        {
            for (CameraCheck const& check : checks)
            {
                if (check.state == State::warn and check.writable)
                {
                    fix(check.feature, check.fix);
                }
            }
        }
        for (CameraCheck const& check : checks)
        {
            char const* action = nullptr;
            char const* reason = nullptr;
            if (check.state == State::manual)
            {
                action = "Check by hand";
                reason = check.hand.c_str();
            }
            else if (check.fix_label != nullptr)
            {
                action = check.fix_label;
                if (check.state == State::ok)
                {
                    reason = "Already set.";
                }
                else if (check.state == State::absent)
                {
                    reason = "Not on this camera.";
                }
                else if (not check.writable)
                {
                    reason = "The camera does not let KickCam change it now.";
                }
            }
            if (check_item(check.state, check.label, check.detail, check.feature.c_str(), action, reason, 3))
            {
                fix(check.feature, check.fix);
            }
        }
        check_item(State::ok, "Black offset", "Fitted per colour from the grey row.");
        Footer next;
        next.reason = no_camera();
        int warnings = 0;
        for (CameraCheck const& check : checks)
        {
            warnings += static_cast<int>(check.state == State::warn);
        }
        if (warnings == 1)
        {
            next.why = "1 setting will reduce accuracy";
            next.look = Look::plain;
        }
        else if (warnings > 1)
        {
            next.why = "Some settings will reduce accuracy";
            next.look = Look::plain;
        }
        return next;
    }

    App::Footer App::frame_step()
    {
        heading("Frame and light");
        note("Place the chart so the camera sees all of it, upright, under one even light.");
        ImGui::Spacing();
        draw_framing(ImGui::GetContentRegionAvail().x);
        note("Avoid: upside down, too small, glare, cut off.");
        ImGui::Spacing();
        ImGui::TextUnformatted("Live check");
        std::array<Check, 5> checks = waiting_checks();
        auto const& sighting = session_->sighting();
        if (session_->streaming() and sighting)
        {
            checks = framing_checks(*sighting);
        }
        for (Check const& check : checks)
        {
            check_item(check.state, check.label, check.detail);
        }
        Footer next;
        if (not session_->streaming())
        {
            next.reason = "Start the stream: the check needs live frames.";
        }
        else if (blocks(checks) or not sighting)
        {
            next.why = "Waiting for an upright chart";
            next.reason = "Waiting for the chart, found and upright.";
        }
        else if (warns(checks))
        {
            next.why = "Works, with lower accuracy";
            next.next = "Continue anyway";
            next.look = Look::plain;
        }
        return next;
    }

    App::Footer App::exposure_step()
    {
        Session& session = *session_;
        heading("Exposure and white balance");
        note("Expose for the chart's white patch, then KickCam balances on a grey patch.");
        ImGui::Spacing();
        if (session.exposure_owner() == Owner::camera)
        {
            begin_box(Tone::warn);
            ImGui::TextUnformatted("Camera auto exposure is on: it will change the exposure while measuring.");
            if (small_button("Turn off"))
            {
                fix("ExposureAuto", "Off");
            }
            end_box();
            ImGui::Spacing();
        }
        Feature const& gain_auto = session.feature("GainAuto");
        if (gain_auto.readable and gain_auto.entry != "Off")
        {
            begin_box(Tone::warn);
            ImGui::TextUnformatted("Camera auto gain is on: it will change the gain while measuring.");
            char const* reason = nullptr;
            if (not gain_auto.writable)
            {
                reason = "The camera does not let KickCam change it now.";
            }
            if (small_button("Turn off##gain", Look::plain, reason))
            {
                fix("GainAuto", "Off");
            }
            end_box();
            ImGui::Spacing();
        }

        auto const& sighting = session.sighting();
        bool const seen = session.streaming() and sighting and sighting->has_value();
        bool upright = false;
        double white = 0.0;
        double black = 0.0;
        bool clipped = false;
        if (seen)
        {
            Sighting const& chart = **sighting;
            upright = framing_checks(*sighting)[1].state == State::ok;
            white = brightest_code(chart.patches, WHITE_PATCH);
            black = brightest_code(chart.patches, BLACK_PATCH);
            clipped = chart.patches.clipped[WHITE_PATCH] and white > 128.0;
        }
        State state = State::wait;
        std::string title = "Looking for the chart";
        std::string detail = "The meter reads the chart's white patch.";
        if (seen)
        {
            state = exposure_state(white, clipped, exposure_state_);
            switch (state)
            {
                case State::ok:
                {
                    title = "Exposure is good";
                    detail = std::format("The white patch reads {:.0f}, below clipping at {}.", white, processing::CLIPPED);
                    break;
                }
                case State::warn:
                {
                    title = "Too dark";
                    detail = std::format("The white patch reads {:.0f}. Noise will limit the fit.", white);
                    break;
                }
                default:
                {
                    title = "White patch is clipping";
                    detail = std::format("The white patch reaches {:.0f}. Clipped patches cannot be measured.", white);
                    break;
                }
            }
        }
        begin_box(Tone::idle);
        state_mark(state);
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(title.c_str());
        fixed_text(detail.c_str(), 2);

        ImDrawList* drawing = ImGui::GetWindowDrawList();
        float const width = ImGui::GetContentRegionAvail().x - scaled(8.0f);
        float const height = scaled(26.0f);
        ImVec2 const at = ImGui::GetCursorScreenPos();
        struct Zone
        {
            float end;
            ImU32 shade;
            char const* label;
        };
        std::array const zones{Zone{170.0f, IM_COL32(138, 106, 42, 255), "too dark"}, Zone{200.0f, IM_COL32(79, 138, 94, 255), "low"},
                               Zone{250.0f, colour::OK, "good"}, Zone{255.0f, colour::BAD, ""}};
        float begin = 0.0f;
        for (Zone const& zone : zones)
        {
            ImVec2 const from(at.x + width * begin / 255.0f, at.y);
            ImVec2 const to(at.x + width * zone.end / 255.0f, at.y + height);
            drawing->AddRectFilled(from, to, zone.shade);
            ImVec2 const label = ImGui::CalcTextSize(zone.label);
            if (label.x < to.x - from.x)
            {
                drawing->AddText(ImVec2((from.x + to.x - label.x) / 2.0f, at.y + (height - label.y) / 2.0f), IM_COL32(13, 15, 18, 255), zone.label);
            }
            begin = zone.end;
        }
        if (seen)
        {
            float const x = at.x + width * static_cast<float>(std::min(white, 255.0)) / 255.0f;
            drawing->AddRectFilled(ImVec2(x - scaled(1.5f), at.y - scaled(2.0f)), ImVec2(x + scaled(1.5f), at.y + height + scaled(2.0f)),
                                   IM_COL32(255, 255, 255, 255));
        }
        ImGui::Dummy(ImVec2(width, height));
        for (auto const& [code, text] : {std::pair{0.0f, "0"}, std::pair{170.0f, "170"}, std::pair{250.0f, "250"}})
        {
            ImVec2 const size = ImGui::CalcTextSize(text);
            float const x = std::min(at.x + width * code / 255.0f, at.x + width - size.x);
            drawing->AddText(ImVec2(x, at.y + height + scaled(3.0f)), colour::DIM, text);
        }
        ImGui::Dummy(ImVec2(width, ImGui::GetTextLineHeight()));

        char const* time_reason = nullptr;
        if (session.exposure_owner() == Owner::camera)
        {
            time_reason = "Turn off camera auto exposure first.";
        }
        Feature& time = session.feature("ExposureTime");
        row("Exposure time", time_reason != nullptr);
        if (session.exposure_owner() == Owner::kickcam and time_reason == nullptr)
        {
            time_reason = "KickCam auto sets it: choose Off on the Capture page to set it here.";
        }
        control(time, time_reason, true);
        end_row("ExposureTime");
        exposure_state_ = state;
        char const* set_reason = nullptr;
        std::string label = "Set exposure";
        if (session.exposure_owner() == Owner::camera)
        {
            set_reason = "Turn off camera auto exposure first.";
        }
        else if (not time.writable)
        {
            set_reason = "The camera does not let KickCam change it now.";
        }
        else if (not seen)
        {
            set_reason = "Waiting for the chart.";
        }
        else if (state == State::ok)
        {
            set_reason = "The white patch is in range: nothing to change.";
            label = std::format("Exposure {:.1f} ms: good", time.real / 1000.0);
        }
        if (seen and state != State::ok)
        {
            double wanted = std::clamp(exposure_for_white(time.real, white, clipped), time.real_min, time.real_max);
            wanted = std::round(wanted / 100.0) * 100.0;
            if (exposure_wanted_ <= 0.0 or std::abs(wanted - exposure_wanted_) > 0.03 * exposure_wanted_)
            {
                exposure_wanted_ = wanted;
            }
            label = std::format("Set exposure to {:.1f} ms", exposure_wanted_ / 1000.0);
        }
        else
        {
            exposure_wanted_ = 0.0;
        }
        float const set_width = ImGui::CalcTextSize("Set exposure to 9999.9 ms").x + 2.0f * ImGui::GetStyle().FramePadding.x;
        if (button(label.c_str(), Look::primary, set_reason, "Puts the white patch near 230.", set_width))
        {
            if (session.exposure_owner() == Owner::kickcam)
            {
                session.set_exposure_owner(Owner::off);
            }
            session.write(time, std::clamp(exposure_wanted_, time.real_min, time.real_max));
        }
        end_box();
        ImGui::Spacing();
        if (seen)
        {
            check_item(State::ok, std::format("Black patch reads {:.0f}", black).c_str(), "The fit removes the remaining offset per colour.");
        }
        else
        {
            check_item(State::wait, "Black patch", "Read once the chart is seen.");
        }

        ImGui::Spacing();
        ImGui::TextUnformatted("White balance");
        char const* card_reason = nullptr;
        if (wizard_.target() != Target::passport)
        {
            card_reason = "Only the ColorChecker Passport has a separate grey card.";
        }
        std::array<Choice<BalanceSource>, 2> const sources{{
            {BalanceSource::chart, "Chart grey patch"},
            {BalanceSource::card, "Grey card", nullptr, card_reason},
        }};
        BalanceSource source = wizard_.source();
        row("Balance on");
        if (segmented<BalanceSource>("source", sources, source))
        {
            wizard_.set_source(source);
            balancing_ = Balancing::waiting;
            card_balanced_ = false;
        }
        end_row();

        std::string gains = "";
        auto const& balance = session.balance();
        if (balance[0] and balance[2])
        {
            gains = std::format("Red gain {:.2f}, blue gain {:.2f}.", balance[0]->value, balance[2]->value);
        }
        float const action_width = ImGui::CalcTextSize("Balance on card").x + 2.0f * scaled(7.0f);
        char const* const idle_reason = "Nothing to redo yet.";
        if (session.balance_owner() == Owner::camera)
        {
            if (check_item(State::warn, "Camera auto white balance is on", "It changes the gains between frames. KickCam balances on the "
                           "chart instead.", "BalanceWhiteAuto", "Turn off", nullptr, 2, action_width))
            {
                fix("BalanceWhiteAuto", "Off");
            }
        }
        else if (not session.balance_adjustable())
        {
            check_item(State::ok, "Balanced by the fit", "The camera has no writable red and blue gains: the fit balances on the grey row.", nullptr,
                       "Again", "The fit balances it: nothing to redo.", 3, action_width);
        }
        else if (wizard_.source() == BalanceSource::card)
        {
            if (session.balancing_once())
            {
                check_item(State::wait, "Balancing on the grey card...", "Keep the card in the middle of the image.", nullptr, "Again",
                           "Balancing now.", 2, action_width);
            }
            else if (card_balanced_ and session.balanced_once() == Balanced::settled)
            {
                if (check_item(State::ok, "Balanced on the grey card", gains + " Now show the chart again.", nullptr, "Again", nullptr, 2,
                                action_width))
                {
                    card_balanced_ = false;
                }
            }
            else if (card_balanced_)
            {
                if (check_item(State::warn, "The grey card balance did not settle", explain(session.balanced_once()), nullptr, "Again", nullptr, 3,
                                action_width))
                {
                    card_balanced_ = false;
                }
            }
            else
            {
                char const* reason = nullptr;
                if (not session.streaming())
                {
                    reason = "Start the stream first.";
                }
                if (check_item(State::wait, "Show the grey card",
                               "Open the Passport on its grey card, fill the middle of the image with it, then press Balance.", nullptr,
                               "Balance on card", reason, 3, action_width))
                {
                    uint32_t const w = display_.width();
                    uint32_t const h = display_.height();
                    session.set_reference({w / 3, h / 3, w / 3, h / 3});
                    if (session.balance_owner() == Owner::kickcam)
                    {
                        session.set_balance_owner(Owner::off);
                    }
                    session.balance_once();
                    card_balanced_ = true;
                }
            }
        }
        else
        {
            if (balancing_ == Balancing::waiting and seen and upright and state == State::ok)
            {
                Sighting const& chart = **sighting;
                session.set_reference(patch_box(chart.corners, GREY_PATCH, chart.width, chart.height));
                if (session.balance_owner() == Owner::kickcam)
                {
                    session.set_balance_owner(Owner::off);
                }
                session.balance_once();
                balancing_ = Balancing::running;
            }
            if (balancing_ == Balancing::running and not session.balancing_once())
            {
                balancing_ = Balancing::failed;
                if (session.balanced_once() == Balanced::settled)
                {
                    balancing_ = Balancing::done;
                    log_.info(std::format("Balanced on Neutral 5. {}", gains));
                }
            }
            switch (balancing_)
            {
                case Balancing::waiting:
                {
                    check_item(State::wait, "White balance waits", "It runs on the Neutral 5 patch once the exposure is good and the chart upright.", nullptr, "Again",
                               idle_reason, 2, action_width);
                    break;
                }
                case Balancing::running:
                {
                    check_item(State::wait, "Balancing on Neutral 5...", "Keep the chart still.", nullptr, "Again", "Balancing now.", 2, action_width);
                    break;
                }
                case Balancing::done:
                {
                    if (check_item(State::ok, "Balanced on Neutral 5", gains + " Done automatically.", nullptr, "Again", nullptr, 2, action_width))
                    {
                        balancing_ = Balancing::waiting;
                    }
                    break;
                }
                case Balancing::failed:
                {
                    if (check_item(State::warn, "The balance on Neutral 5 did not settle", explain(session.balanced_once()), nullptr, "Again", nullptr, 3,
                                action_width))
                    {
                        balancing_ = Balancing::waiting;
                    }
                    break;
                }
            }
        }

        Footer next;
        if (state == State::bad)
        {
            next.reason = "Fix the exposure: clipped patches cannot be measured.";
        }
        else if (char const* held = camera_auto())
        {
            next.reason = held;
        }
        else if (not session.streaming())
        {
            next.reason = "Start the stream.";
        }
        else if (not seen or not upright)
        {
            next.reason = "Go back: the chart is not found upright.";
        }
        else if (session.balancing_once())
        {
            next.reason = "Wait for the white balance.";
        }
        return next;
    }

    App::Footer App::measure_step()
    {
        Calibration& calibration = session_->calibration();
        heading("Measure");
        note("Keep the chart and the camera still. KickCam averages 8 frames to remove noise, then fits the correction.");
        ImGui::Spacing();
        begin_box(Tone::idle);
        ImDrawList* drawing = ImGui::GetWindowDrawList();
        float const gap = scaled(4.0f);
        float const width = (ImGui::GetContentRegionAvail().x - scaled(8.0f) - gap * (Calibration::FRAMES - 1)) / Calibration::FRAMES;
        ImVec2 const at = ImGui::GetCursorScreenPos();
        int measured = 0;
        if (measure_started_)
        {
            measured = calibration.measured();
        }
        for (int i = 0; i < Calibration::FRAMES; ++i)
        {
            ImVec2 const from(at.x + static_cast<float>(i) * (width + gap), at.y);
            ImVec2 const to(from.x + width, from.y + scaled(26.0f));
            ImU32 fill = colour::PANEL3;
            ImU32 ink = colour::MUTED;
            if (i < measured)
            {
                fill = IM_COL32(31, 107, 69, 255);
                ink = IM_COL32(255, 255, 255, 255);
            }
            drawing->AddRectFilled(from, to, fill, scaled(4.0f));
            std::string const number = std::format("{}", i + 1);
            ImVec2 const size = ImGui::CalcTextSize(number.c_str());
            drawing->AddText(ImVec2((from.x + to.x - size.x) / 2.0f, (from.y + to.y - size.y) / 2.0f), ink, number.c_str());
        }
        ImGui::Dummy(ImVec2(ImGui::GetContentRegionAvail().x - scaled(8.0f), scaled(26.0f)));
        ImGui::ProgressBar(static_cast<float>(measured) / Calibration::FRAMES, ImVec2(-scaled(8.0f), scaled(8.0f)), "");
        note("Exposure, gain and white balance stay fixed while measuring.");
        std::string progress;
        if (calibration.running())
        {
            progress = std::format("Measuring frame {} of {}...", std::min(measured + 1, Calibration::FRAMES), Calibration::FRAMES);
        }
        fixed_text(progress.c_str(), 1);
        float const start_width = ImGui::CalcTextSize("Start measuring").x + 2.0f * ImGui::GetStyle().FramePadding.x;
        if (calibration.running())
        {
            if (button("Cancel", Look::plain, nullptr, "Stops measuring: no fit, the colours stay as they are.", start_width))
            {
                session_->cancel_measuring();
            }
        }
        else
        {
            char const* reason = camera_auto();
            if (not session_->streaming())
            {
                reason = "Start the stream first.";
            }
            if (button("Start measuring", Look::primary, reason, nullptr, start_width))
            {
                session_->start_measuring();
                measure_started_ = true;
            }
        }
        end_box();
        ImGui::Spacing();
        if (measure_started_ and not calibration.running() and not wizard_.fitted())
        {
            begin_box(Tone::warn);
            fixed_text(calibration.status().c_str(), 3, ImGui::GetColorU32(ImGuiCol_Text));
            end_box();
            ImGui::Spacing();
        }
        std::string const chart = std::format("{}, found in every frame so far.", info(wizard_.target()).name);
        check_item(State::ok, "Chart", chart);
        check_item(State::ok, "Black offset", "Fitted from the grey row.");
        Footer next;
        if (not wizard_.fitted())
        {
            next.reason = "Measure first.";
        }
        return next;
    }

    void App::scale(double after, double before, double worst, bool labelled)
    {
        ImDrawList* drawing = ImGui::GetWindowDrawList();
        float const width = ImGui::GetContentRegionAvail().x - scaled(10.0f);
        float height = scaled(10.0f);
        if (labelled)
        {
            height = ImGui::GetTextLineHeight() * 2.0f + scaled(6.0f);
        }
        ImVec2 const at = ImGui::GetCursorScreenPos();
        struct Zone
        {
            double end;
            ImU32 shade;
            char const* name;
            char const* range;
        };
        std::array const zones{Zone{2.0, colour::INVISIBLE, "Invisible", "under 2"}, Zone{5.0, colour::GOOD, "Good", "2 to 5"},
                               Zone{10.0, colour::VISIBLE, "Visible", "5 to 10"}, Zone{SCALE_END, colour::POOR, "Poor", "over 10"}};
        double begin = 0.0;
        for (Zone const& zone : zones)
        {
            ImVec2 const from(at.x + width * scale_position(begin), at.y);
            ImVec2 const to(at.x + width * scale_position(zone.end), at.y + height);
            drawing->AddRectFilled(from, to, zone.shade);
            if (labelled)
            {
                ImU32 const ink = IM_COL32(13, 15, 18, 255);
                drawing->AddText(ImVec2(from.x + scaled(3.0f), from.y + scaled(3.0f)), ink, zone.name);
                drawing->AddText(ImVec2(from.x + scaled(3.0f), from.y + scaled(3.0f) + ImGui::GetTextLineHeight()), ink, zone.range);
            }
            begin = zone.end;
        }
        ImGui::Dummy(ImVec2(width, height));
        std::string before_text = std::format("before {:.1f}", before);
        if (before > SCALE_END)
        {
            before_text += " >";
        }
        struct Mark
        {
            double value;
            std::string text;
            ImU32 ink;
        };
        std::vector<Mark> marks{{after, std::format("after {:.1f}", after), colour::INK}};
        if (worst >= 0.0)
        {
            marks.push_back({worst, std::format("worst {:.1f}", worst), colour::MUTED});
        }
        marks.push_back({before, before_text, colour::MUTED});
        ImVec2 const below = ImGui::GetCursorScreenPos();
        std::vector<Span> spans;
        for (Mark const& mark : marks)
        {
            float const size = ImGui::CalcTextSize(mark.text.c_str()).x;
            float const x = at.x + width * scale_position(mark.value);
            float const left = std::clamp(x - size / 2.0f, at.x, at.x + width - size);
            spans.push_back({left, left + size + scaled(6.0f)});
        }
        std::vector<std::size_t> const lines = stack(spans);
        float const tip = scaled(6.0f);
        for (std::size_t i = marks.size(); i-- > 0;)
        {
            float const x = at.x + width * scale_position(marks[i].value);
            drawing->AddTriangleFilled(ImVec2(x, below.y), ImVec2(x - tip, below.y + tip * 1.4f), ImVec2(x + tip, below.y + tip * 1.4f),
                                       marks[i].ink);
            float const y = below.y + tip * 1.6f + static_cast<float>(lines[i]) * ImGui::GetTextLineHeight();
            drawing->AddText(ImVec2(spans[i].begin, y), marks[i].ink, marks[i].text.c_str());
        }
        ImGui::Dummy(ImVec2(width, scaled(10.0f) + static_cast<float>(marks.size()) * ImGui::GetTextLineHeight()));
    }

    App::Footer App::results_step()
    {
        Footer next;
        next.next = "Keep and save...";
        auto const& fitted = session_->calibration().fitted();
        if (not fitted)
        {
            note("No fit to show: measure first.");
            next.reason = "Measure first.";
            return next;
        }
        Summary const summary = summarise(*fitted);
        heading("Results");
        note("Applied to the live view. Drag the line on the image to compare.");
        big(name(summary.verdict), grade_colour(summary.verdict));
        std::string const average = std::format("average colour error {:.1f}, was {:.1f}", fitted->after.mean, fitted->before.mean);
        ImGui::TextUnformatted(average.c_str());
        Swatch const& worst = summary.swatches[summary.worst];
        std::string grade = name(worst.grade);
        std::ranges::transform(grade, grade.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
        std::string const worst_text = std::format("Worst patch: {}, {:.1f} ({}). {} of 24 patches used.", PATCH_NAMES[summary.worst],
                                                   worst.error_after, grade, summary.used);
        fixed_text(worst_text.c_str(), 2);
        ImGui::Spacing();
        scale(fitted->after.mean, fitted->before.mean, worst.error_after, true);

        note("Each patch: before, reference and after, then its error after. Hover for values.");
        float const gap = scaled(6.0f);
        float const cell = (ImGui::GetContentRegionAvail().x - 5.0f * gap) / 6.0f;
        float const colours = scaled(44.0f);
        float const height = colours + ImGui::GetTextLineHeight() + scaled(8.0f);
        ImDrawList* drawing = ImGui::GetWindowDrawList();
        for (std::size_t patch = 0; patch < processing::PATCHES; ++patch)
        {
            Swatch const& swatch = summary.swatches[patch];
            if (patch % 6 != 0)
            {
                ImGui::SameLine(0.0f, gap);
            }
            ImVec2 const at = ImGui::GetCursorScreenPos();
            ImGui::PushID(static_cast<int>(patch));
            ImGui::InvisibleButton("##swatch", ImVec2(cell, height));
            ImGui::SetItemTooltip("%s", describe(swatch, patch).c_str());
            ImGui::PopID();
            int alpha = 255;
            if (not swatch.used)
            {
                alpha = 115;
            }
            ImVec2 const end(at.x + cell, at.y + height);
            drawing->AddRectFilled(at, end, colour::PANEL2, scaled(6.0f));
            drawing->AddRect(at, end, colour::LINE, scaled(6.0f));
            float const third = (cell - scaled(6.0f)) / 3.0f;
            float const top = at.y + scaled(3.0f);
            std::array const parts{swatch.before, swatch.reference, swatch.after};
            for (std::size_t part = 0; part < parts.size(); ++part)
            {
                float const left = at.x + scaled(3.0f) + static_cast<float>(part) * third;
                drawing->AddRectFilled(ImVec2(left, top), ImVec2(left + third, top + colours), srgb(parts[part], alpha));
            }
            float const text_y = top + colours + scaled(3.0f);
            if (swatch.used)
            {
                std::string const error = std::format("{:.1f}", swatch.error_after);
                drawing->AddText(ImVec2(at.x + scaled(5.0f), text_y), colour::INK, error.c_str());
                drawing->AddCircleFilled(ImVec2(end.x - scaled(9.0f), text_y + ImGui::GetTextLineHeight() / 2.0f), scaled(4.0f),
                                         grade_colour(swatch.grade));
            }
            else
            {
                drawing->AddText(ImVec2(at.x + scaled(5.0f), text_y), colour::DIM, "not used");
            }
        }
        ImGui::Spacing();
        for (std::string const& hint : summary.hints)
        {
            info(hint.c_str());
            ImGui::Spacing();
        }
        if (small_button("Measure again"))
        {
            go(Step::measure);
            measure_started_ = false;
        }
        ImGui::SameLine();
        if (small_button("Discard", Look::plain, nullptr, "Back to the colours before this calibration."))
        {
            session_->discard_fit();
            wizard_.set_fitted(false);
            go(Step::exposure);
            measure_started_ = false;
        }
        if (advanced("results_values", "Fitted values"))
        {
            std::string const gains = std::format("Gains          {:.3f}  {:.3f}  {:.3f}", fitted->gains[0], fitted->gains[1], fitted->gains[2]);
            std::string const offsets = std::format("Black offsets  {:.4f}  {:.4f}  {:.4f}", fitted->black_offsets[0], fitted->black_offsets[1],
                                                    fitted->black_offsets[2]);
            std::string const worsts = std::format("Worst before   {:.1f}   after {:.1f}", fitted->before.max, fitted->after.max);
            ImGui::TextUnformatted(gains.c_str());
            ImGui::TextUnformatted(offsets.c_str());
            ImGui::TextUnformatted(worsts.c_str());
            for (std::size_t line = 0; line < 3; ++line)
            {
                std::string const matrix = std::format("  {:7.3f} {:7.3f} {:7.3f}", fitted->matrix[3 * line], fitted->matrix[3 * line + 1],
                                                       fitted->matrix[3 * line + 2]);
                ImGui::TextUnformatted(matrix.c_str());
            }
        }
        return next;
    }

    App::Footer App::save_step()
    {
        heading("Save");
        note("The calibration is applied to the live view now. Save it to keep it: it goes into the parameter file with the camera "
             "settings it depends on.");
        ImGui::Spacing();
        begin_box(Tone::idle);
        row("File");
        muted(session_->file().c_str());
        ImGui::SameLine();
        if (small_button("Change...", Look::plain, nullptr, "Save under another name."))
        {
            choose_file(Purpose::save_as);
        }
        end_row();
        muted("Lines written for the colour");
        std::string const lines = format_settings(colour_settings(display_.settings()));
        ImGui::TextUnformatted(lines.c_str());
        muted("Camera settings it relies on, saved too");
        std::string relies = relies_;
        auto const& balance = session_->balance();
        if (balance[0] and balance[2])
        {
            relies += std::format("BalanceRatio R {:.2f} B {:.2f}", balance[0]->value, balance[2]->value);
        }
        fixed_text(relies.c_str(), 3, ImGui::GetColorU32(ImGuiCol_Text));
        end_box();
        ImGui::Spacing();
        Footer next;
        if (wizard_saved_)
        {
            std::string const saved = std::format("Saved to {} at {}.", session_->file(), clock_time(wizard_saved_at_).substr(0, 5));
            info(saved.c_str());
            next.next = "Done";
            next.on_next = [this]
            {
                close_calibration(false);
                page_ = Page::colour;
            };
            return next;
        }
        next.next = "Save";
        next.on_next = [this] { save(); };
        next.extra = "Keep without saving";
        next.on_extra = [this]
        {
            close_calibration(false);
            page_ = Page::colour;
        };
        return next;
    }

    void App::wizard_view()
    {
        Step const step = wizard_.step();
        bool const after = step == Step::results or step == Step::save;
        bool const plain_ready = plain_.width() == display_.width() and plain_.width() > 0;
        Picture picture{display_.texture(), 0, display_.width(), display_.height(), display_.mirror_x(), display_.mirror_y()};
        if (plain_ready)
        {
            if (not after or result_compare_ == Compare::uncalibrated)
            {
                picture.texture = plain_.texture();
            }
            else if (result_compare_ == Compare::split)
            {
                picture.before = plain_.texture();
            }
        }
        wizard_view_.draw(picture, false);
        session_->set_hover(wizard_view_.hovered());

        ImDrawList* drawing = ImGui::GetWindowDrawList();
        ImVec2 const view_min = wizard_view_.view_min();
        ImVec2 const view_max = wizard_view_.view_max();
        drawing->PushClipRect(view_min, view_max, true);
        auto tag = [&](char const* text, ImVec2 at, ImU32 ink)
        {
            ImVec2 const text_size = ImGui::CalcTextSize(text);
            ImVec2 const size(text_size.x + scaled(12.0f), text_size.y + scaled(6.0f));
            at.x = std::max(std::min(at.x, view_max.x - size.x), view_min.x);
            at.y = std::max(std::min(at.y, view_max.y - size.y), view_min.y);
            drawing->AddRectFilled(at, ImVec2(at.x + size.x, at.y + size.y), IM_COL32(10, 12, 14, 205), scaled(3.0f));
            drawing->AddText(ImVec2(at.x + scaled(6.0f), at.y + scaled(3.0f)), ink, text);
        };
        auto patches = [&](processing::Corners const& corners, bool only_neutrals)
        {
            double const half = std::hypot(corners[1].x - corners[0].x, corners[1].y - corners[0].y) / 5.0 / 4.0;
            std::array<processing::Point, processing::PATCHES> const centres = processing::patch_centres(corners);
            for (std::size_t patch = 0; patch < centres.size(); ++patch)
            {
                if (only_neutrals and patch != WHITE_PATCH and patch != GREY_PATCH and patch != BLACK_PATCH)
                {
                    continue;
                }
                ImVec2 const a = wizard_view_.on_screen(centres[patch].x - half, centres[patch].y - half);
                ImVec2 const b = wizard_view_.on_screen(centres[patch].x + half, centres[patch].y + half);
                drawing->AddRect(ImVec2(std::min(a.x, b.x), std::min(a.y, b.y)), ImVec2(std::max(a.x, b.x), std::max(a.y, b.y)),
                                 IM_COL32(62, 224, 122, 255), 0.0f, 0, scaled(1.5f));
            }
        };
        auto hull = [&](processing::Corners const& corners, ImU32 shade, float thickness)
        {
            double const ux = (corners[1].x - corners[0].x) / 5.0 * 0.75;
            double const uy = (corners[1].y - corners[0].y) / 5.0 * 0.75;
            double const vx = (corners[3].x - corners[0].x) / 3.0 * 0.75;
            double const vy = (corners[3].y - corners[0].y) / 3.0 * 0.75;
            std::array const points{wizard_view_.on_screen(corners[0].x - ux - vx, corners[0].y - uy - vy),
                                    wizard_view_.on_screen(corners[1].x + ux - vx, corners[1].y + uy - vy),
                                    wizard_view_.on_screen(corners[2].x + ux + vx, corners[2].y + uy + vy),
                                    wizard_view_.on_screen(corners[3].x - ux + vx, corners[3].y - uy + vy)};
            drawing->AddPolyline(points.data(), static_cast<int>(points.size()), shade, ImDrawFlags_Closed, thickness);
            ImVec2 corner = points[0];
            for (ImVec2 const& point : points)
            {
                corner = ImVec2(std::min(corner.x, point.x), std::min(corner.y, point.y));
            }
            return corner;
        };
        auto const& sighting = session_->sighting();
        bool const looking = step == Step::frame or step == Step::exposure;
        if (looking and session_->streaming() and sighting and sighting->has_value())
        {
            Sighting const& chart = **sighting;
            std::array<Check, 5> const checks = framing_checks(*sighting);
            if (checks[1].state != State::ok)
            {
                ImVec2 const top = hull(chart.corners, colour::BAD, scaled(3.0f));
                tag(checks[1].detail.substr(0, checks[1].detail.find(':')).c_str(), ImVec2(top.x, top.y - scaled(26.0f)), colour::BAD);
            }
            else
            {
                patches(chart.corners, step == Step::exposure);
                if (checks[2].state != State::ok)
                {
                    ImVec2 const top = hull(chart.corners, colour::WARN, scaled(2.0f));
                    tag("Size: see the checklist", ImVec2(top.x, top.y - scaled(26.0f)), colour::WARN);
                }
                else if (step == Step::frame)
                {
                    ImVec2 const top = hull(chart.corners, IM_COL32(62, 224, 122, 160), scaled(1.0f));
                    tag("Chart found", ImVec2(top.x, top.y - scaled(26.0f)), colour::INK);
                }
                if (step == Step::exposure)
                {
                    std::array<processing::Point, processing::PATCHES> const centres = processing::patch_centres(chart.corners);
                    double const half = std::hypot(chart.corners[1].x - chart.corners[0].x, chart.corners[1].y - chart.corners[0].y) / 10.0;
                    std::string const white = std::format("white {:.0f}", brightest_code(chart.patches, WHITE_PATCH));
                    std::string const black = std::format("black {:.0f}", brightest_code(chart.patches, BLACK_PATCH));
                    tag(white.c_str(), wizard_view_.on_screen(centres[WHITE_PATCH].x - half, centres[WHITE_PATCH].y + half), colour::INK);
                    tag("grey", wizard_view_.on_screen(centres[GREY_PATCH].x - half, centres[GREY_PATCH].y + half), colour::INK);
                    tag(black.c_str(), wizard_view_.on_screen(centres[BLACK_PATCH].x - half, centres[BLACK_PATCH].y + half), colour::INK);
                }
            }
        }
        auto const& corners = session_->calibration().corners();
        if (step == Step::measure and session_->measuring() and corners)
        {
            patches(*corners, false);
        }
        drawing->PopClipRect();

        float const margin = scaled(10.0f);
        if (after)
        {
            ImGui::SetCursorScreenPos(ImVec2(view_min.x + margin, view_min.y + margin));
            begin_box(Tone::idle, false);
            segmented<Compare>("result_compare", RESULT_COMPARE, result_compare_);
            end_box();
        }
        char const* banner = nullptr;
        if (not session_->acquiring() and not session_->changing())
        {
            banner = "The camera is stopped.";
        }
        else if ((looking or step == Step::measure) and session_->streaming() and (not sighting or not sighting->has_value())
                 and not session_->measuring())
        {
            banner = "Looking for the chart...";
        }
        if (banner != nullptr)
        {
            float const banner_width = ImGui::CalcTextSize(banner).x + scaled(110.0f);
            ImGui::SetCursorScreenPos(ImVec2((view_min.x + view_max.x - banner_width) / 2.0f, view_min.y + scaled(56.0f)));
            begin_box(Tone::idle, false);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(banner);
            if (not session_->acquiring())
            {
                ImGui::SameLine();
                if (small_button("Start", Look::go, start_reason()))
                {
                    start_stop();
                }
            }
            end_box();
        }
        ImGui::SetCursorScreenPos(ImVec2(view_min.x + margin, view_max.y - ImGui::GetTextLineHeight() - scaled(26.0f)));
        begin_box(Tone::idle, false);
        if (session_->readout().empty())
        {
            muted("move over the image");
        }
        else
        {
            muted(session_->readout().c_str());
        }
        end_box();
    }
}
