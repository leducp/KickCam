#include "Theme.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <format>
#include <string>

#include "Embedded.h"

namespace kickcam::ui
{
    namespace
    {
        constexpr float LABEL_WIDTH = 112.0f;
        constexpr float FONT_SIZE = 14.0f;

        ImFont* mono_ = nullptr;

        float scale_ = 1.0f;
        bool expert_ = false;
        bool mode_changed_ = false;

        struct Box
        {
            ImDrawListSplitter splitter;
            Tone tone{Tone::idle};
            bool full_width{true};
            float right{0.0f}; // screen x
            bool open{false};
        };

        Box box_;

        struct Colours
        {
            ImU32 text;
            ImU32 border;
            ImU32 fill;
        };

        Colours tone_colours(Tone tone)
        {
            switch (tone)
            {
                case Tone::ok:   { return {IM_COL32(159, 227, 192, 255), IM_COL32(40, 90, 64, 255), IM_COL32(21, 41, 31, 255)}; }
                case Tone::warn: { return {IM_COL32(243, 211, 155, 255), IM_COL32(107, 75, 23, 255), IM_COL32(42, 36, 23, 255)}; }
                case Tone::bad:  { return {IM_COL32(255, 180, 172, 255), IM_COL32(109, 42, 36, 255), IM_COL32(46, 21, 18, 255)}; }
                case Tone::busy: { return {IM_COL32(188, 215, 251, 255), IM_COL32(36, 70, 110, 255), IM_COL32(22, 38, 58, 255)}; }
                case Tone::idle: { return {colour::INK, colour::LINE, IM_COL32(18, 20, 23, 225)}; }
            }
            return {colour::INK, colour::LINE, IM_COL32(18, 20, 23, 225)};
        }

        struct Pushed
        {
            int colours{0};
        };

        Pushed push_look(Look look)
        {
            Pushed pushed;
            auto push = [&](ImGuiCol slot, ImU32 value)
            {
                ImGui::PushStyleColor(slot, value);
                ++pushed.colours;
            };
            switch (look)
            {
                case Look::primary:
                {
                    push(ImGuiCol_Button, colour::ACCENT2);
                    push(ImGuiCol_ButtonHovered, IM_COL32(53, 119, 220, 255));
                    push(ImGuiCol_ButtonActive, IM_COL32(63, 127, 224, 255));
                    push(ImGuiCol_Text, IM_COL32(255, 255, 255, 255));
                    break;
                }
                case Look::go:
                {
                    push(ImGuiCol_Button, IM_COL32(31, 107, 69, 255));
                    push(ImGuiCol_ButtonHovered, IM_COL32(37, 122, 80, 255));
                    push(ImGuiCol_ButtonActive, IM_COL32(44, 138, 90, 255));
                    push(ImGuiCol_Text, IM_COL32(255, 255, 255, 255));
                    break;
                }
                case Look::stop:
                {
                    push(ImGuiCol_Button, IM_COL32(122, 43, 38, 255));
                    push(ImGuiCol_ButtonHovered, IM_COL32(140, 50, 44, 255));
                    push(ImGuiCol_ButtonActive, IM_COL32(154, 58, 51, 255));
                    push(ImGuiCol_Text, IM_COL32(255, 255, 255, 255));
                    break;
                }
                case Look::ghost:
                {
                    push(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
                    break;
                }
                case Look::plain:
                {
                    break;
                }
            }
            return pushed;
        }

        void stroke(ImDrawList* drawing, ImVec2 origin, float unit, std::span<ImVec2 const> points, ImU32 colour, bool closed)
        {
            std::array<ImVec2, 8> scaled_points{};
            std::size_t count = 0;
            for (ImVec2 const& point : points)
            {
                scaled_points[count] = ImVec2(origin.x + point.x * unit, origin.y + point.y * unit);
                ++count;
            }
            ImDrawFlags flags = ImDrawFlags_None;
            if (closed)
            {
                flags = ImDrawFlags_Closed;
            }
            drawing->AddPolyline(scaled_points.data(), static_cast<int>(count), colour, flags, 1.8f * scale_);
        }

        // On a 24 x 24 grid.
        void draw_icon(ImDrawList* drawing, Icon icon, ImVec2 origin, float unit, ImU32 colour)
        {
            float const width = 1.8f * scale_;
            auto at = [&](float x, float y) { return ImVec2(origin.x + x * unit, origin.y + y * unit); };
            switch (icon)
            {
                case Icon::camera:
                {
                    std::array const body{ImVec2(3, 8), ImVec2(7, 8), ImVec2(9, 5), ImVec2(15, 5), ImVec2(17, 8), ImVec2(21, 8),
                                          ImVec2(21, 19), ImVec2(3, 19)};
                    stroke(drawing, origin, unit, body, colour, true);
                    drawing->AddCircle(at(12, 13), 4.0f * unit, colour, 0, width);
                    break;
                }
                case Icon::palette:
                {
                    drawing->AddRect(at(3, 5), at(21, 19), colour, 1.5f * unit, 0, width);
                    drawing->AddLine(at(9, 5), at(9, 19), colour, width);
                    drawing->AddLine(at(15, 5), at(15, 19), colour, width);
                    drawing->AddLine(at(3, 12), at(21, 12), colour, width);
                    break;
                }
                case Icon::monitor:
                {
                    drawing->AddRect(at(3, 4), at(21, 16), colour, 1.5f * unit, 0, width);
                    drawing->AddLine(at(8, 20), at(16, 20), colour, width);
                    drawing->AddLine(at(12, 16), at(12, 20), colour, width);
                    break;
                }
                case Icon::activity:
                {
                    std::array const line{ImVec2(3, 12), ImVec2(7, 12), ImVec2(10, 5), ImVec2(14, 19), ImVec2(17, 12), ImVec2(21, 12)};
                    stroke(drawing, origin, unit, line, colour, false);
                    break;
                }
            }
        }

        ImFont* load_font(std::string_view name)
        {
            for (Embedded const& file : embedded_fonts())
            {
                if (file.name == name)
                {
                    ImFontConfig config;
                    config.FontDataOwnedByAtlas = false;
                    // ImGui only writes to the data to free it, when the atlas owns it.
                    void* data = const_cast<unsigned char*>(file.data.data());
                    return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(data, static_cast<int>(file.data.size()), FONT_SIZE, &config);
                }
            }
            return nullptr;
        }

        float value_width()
        {
            return ImGui::CalcTextSize("10000.00 ms").x;
        }

        // The group carries the slider's state, such as IsItemDeactivatedAfterEdit(), to the caller.
        bool begin_slider(char const* id, ImGuiDataType type, void* value, void const* min, void const* max, ImGuiSliderFlags flags)
        {
            float const room = ImGui::CalcItemWidth();
            ImGui::BeginGroup();
            ImGui::SetNextItemWidth(room - value_width() - ImGui::GetStyle().ItemSpacing.x);
            return ImGui::SliderScalar(id, type, value, min, max, "", flags);
        }

        void end_slider(std::string text)
        {
            while (text.ends_with(' '))
            {
                text.pop_back();
            }
            ImGui::SameLine();
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + value_width() - ImGui::CalcTextSize(text.c_str()).x);
            ImGui::PushTextWrapPos(-1.0f);
            ImGui::TextUnformatted(text.c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndGroup();
        }
    }

    ImVec4 vec(ImU32 colour)
    {
        return ImGui::ColorConvertU32ToFloat4(colour);
    }

    float scaled(float size)
    {
        return size * scale_;
    }

    void apply_theme(float scale)
    {
        scale_ = scale;
        ImGui::GetIO().FontDefault = load_font("DejaVuSans.ttf");
        mono_ = load_font("DejaVuSansMono.ttf");
        ImGuiStyle& style = ImGui::GetStyle();
        style.FontSizeBase = FONT_SIZE;
        style.WindowRounding = scaled(8.0f);
        style.ChildRounding = 0.0f;
        style.PopupRounding = scaled(6.0f);
        style.FrameRounding = scaled(5.0f);
        style.GrabRounding = scaled(4.0f);
        style.TabRounding = scaled(6.0f);
        style.WindowPadding = ImVec2(scaled(14.0f), scaled(12.0f));
        style.FramePadding = ImVec2(scaled(8.0f), scaled(4.0f));
        style.ItemSpacing = ImVec2(scaled(8.0f), scaled(6.0f));
        style.ScrollbarSize = scaled(12.0f);
        style.DisabledAlpha = 0.42f;
        style.WindowBorderSize = 1.0f;
        style.ChildBorderSize = 1.0f;
        style.PopupBorderSize = 1.0f;

        ImVec4* colours = style.Colors;
        colours[ImGuiCol_Text] = vec(colour::INK);
        colours[ImGuiCol_TextDisabled] = vec(colour::DIM);
        colours[ImGuiCol_WindowBg] = vec(colour::PANEL);
        colours[ImGuiCol_ChildBg] = vec(IM_COL32(0, 0, 0, 0));
        colours[ImGuiCol_PopupBg] = vec(colour::PANEL2);
        colours[ImGuiCol_Border] = vec(colour::LINE);
        colours[ImGuiCol_FrameBg] = vec(colour::PANEL2);
        colours[ImGuiCol_FrameBgHovered] = vec(colour::PANEL3);
        colours[ImGuiCol_FrameBgActive] = vec(colour::PANEL3);
        colours[ImGuiCol_MenuBarBg] = vec(colour::BAR);
        colours[ImGuiCol_ScrollbarBg] = vec(IM_COL32(0, 0, 0, 0));
        colours[ImGuiCol_Button] = vec(colour::PANEL3);
        colours[ImGuiCol_ButtonHovered] = vec(IM_COL32(47, 53, 61, 255));
        colours[ImGuiCol_ButtonActive] = vec(IM_COL32(58, 65, 74, 255));
        colours[ImGuiCol_Header] = vec(colour::PANEL3);
        colours[ImGuiCol_HeaderHovered] = vec(IM_COL32(31, 36, 42, 255));
        colours[ImGuiCol_HeaderActive] = vec(colour::SELECTED);
        colours[ImGuiCol_CheckMark] = vec(colour::ACCENT);
        colours[ImGuiCol_SliderGrab] = vec(colour::ACCENT);
        colours[ImGuiCol_SliderGrabActive] = vec(IM_COL32(130, 185, 255, 255));
        colours[ImGuiCol_Separator] = vec(colour::LINE);
        colours[ImGuiCol_Tab] = vec(colour::PANEL);
        colours[ImGuiCol_TabHovered] = vec(colour::PANEL3);
        colours[ImGuiCol_TabSelected] = vec(colour::VIEW);
        colours[ImGuiCol_TabSelectedOverline] = vec(colour::ACCENT);
        colours[ImGuiCol_TableHeaderBg] = vec(colour::PANEL2);
        colours[ImGuiCol_TableBorderLight] = vec(IM_COL32(34, 39, 44, 255));
        colours[ImGuiCol_TableBorderStrong] = vec(colour::LINE);
        colours[ImGuiCol_TableRowBgAlt] = vec(IM_COL32(255, 255, 255, 6));
        colours[ImGuiCol_PlotLines] = vec(colour::ACCENT);
        colours[ImGuiCol_PlotHistogram] = vec(colour::ACCENT);
        colours[ImGuiCol_ModalWindowDimBg] = vec(IM_COL32(4, 5, 7, 160));
        colours[ImGuiCol_TextSelectedBg] = vec(IM_COL32(44, 107, 208, 120));
    }

    ImU32 tone_colour(Tone tone)
    {
        switch (tone)
        {
            case Tone::ok:   { return colour::OK; }
            case Tone::warn: { return colour::WARN; }
            case Tone::bad:  { return colour::BAD; }
            case Tone::busy: { return colour::ACCENT; }
            case Tone::idle: { return colour::DIM; }
        }
        return colour::DIM;
    }

    void set_expert(bool expert, bool changed)
    {
        expert_ = expert;
        mode_changed_ = changed;
    }

    bool expert()
    {
        return expert_;
    }

    bool button(char const* label, Look look, char const* reason, char const* tooltip, float width)
    {
        Pushed const pushed = push_look(look);
        ImGui::BeginDisabled(reason != nullptr);
        bool const clicked = ImGui::Button(label, ImVec2(width, 0.0f));
        ImGui::EndDisabled();
        ImGui::PopStyleColor(pushed.colours);
        if (reason != nullptr)
        {
            ImGui::SetItemTooltip("%s", reason);
        }
        else if (tooltip != nullptr)
        {
            ImGui::SetItemTooltip("%s", tooltip);
        }
        return clicked and reason == nullptr;
    }

    bool small_button(char const* label, Look look, char const* reason, char const* tooltip, float width)
    {
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(scaled(7.0f), scaled(2.0f)));
        bool const clicked = button(label, look, reason, tooltip, width);
        ImGui::PopStyleVar();
        return clicked;
    }

    void begin_greyed(char const* reason)
    {
        ImGui::BeginDisabled(reason != nullptr);
    }

    void end_greyed(char const* reason)
    {
        ImGui::EndDisabled();
        if (reason != nullptr)
        {
            ImGui::SetItemTooltip("%s", reason);
        }
    }

    void align_right(float width)
    {
        float const room = ImGui::GetContentRegionAvail().x - width;
        if (room > 0.0f)
        {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + room);
        }
    }

    void dot(Tone tone)
    {
        float const radius = scaled(4.5f);
        float const height = ImGui::GetTextLineHeight();
        ImVec2 const at = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(at.x + radius, at.y + height / 2.0f), radius, tone_colour(tone));
        ImGui::Dummy(ImVec2(2.0f * radius, height));
    }

    bool pill(char const* text, Tone tone, bool clickable)
    {
        Colours const colours = tone_colours(tone);
        ImVec2 const padding(scaled(9.0f), scaled(1.0f));
        ImVec2 const label = ImGui::CalcTextSize(text);
        ImVec2 const size(label.x + 2.0f * padding.x, label.y + 2.0f * padding.y);
        ImVec2 const at = ImGui::GetCursorScreenPos();
        bool clicked = false;
        if (clickable)
        {
            clicked = ImGui::InvisibleButton(text, size);
        }
        else
        {
            ImGui::Dummy(size);
        }
        ImDrawList* drawing = ImGui::GetWindowDrawList();
        ImVec2 const end(at.x + size.x, at.y + size.y);
        drawing->AddRectFilled(at, end, colours.fill, size.y / 2.0f);
        drawing->AddRect(at, end, colours.border, size.y / 2.0f);
        drawing->AddText(ImVec2(at.x + padding.x, at.y + padding.y), colours.text, text);
        return clicked;
    }

    void muted(char const* text)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, colour::MUTED);
        ImGui::TextUnformatted(text);
        ImGui::PopStyleColor();
    }

    void mono(char const* text, ImU32 ink)
    {
        ImGui::PushFont(mono_, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, ink);
        ImGui::TextUnformatted(text);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }

    float mono_width(char const* text)
    {
        ImGui::PushFont(mono_, 0.0f);
        float const width = ImGui::CalcTextSize(text).x;
        ImGui::PopFont();
        return width;
    }

    void fixed_text(char const* text, int lines, ImU32 ink)
    {
        float width = ImGui::GetContentRegionAvail().x;
        if (box_.open)
        {
            width -= scaled(8.0f);
        }
        float const step = ImGui::GetTextLineHeightWithSpacing();
        ImVec2 const at = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(width, step * static_cast<float>(lines)));
        ImDrawList* drawing = ImGui::GetWindowDrawList();
        ImFont* font = ImGui::GetFont();
        float const size = ImGui::GetFontSize();
        char const* const end = text + std::strlen(text);
        char const* from = text;
        bool clipped = false;
        for (int line = 0; line < lines and from < end; ++line)
        {
            char const* to = font->CalcWordWrapPosition(size, from, end, width);
            if (to == from)
            {
                to = from + 1;
            }
            char const* next = to;
            while (next < end and (*next == ' ' or *next == '\n'))
            {
                ++next;
            }
            std::string shown(from, to);
            while (not shown.empty() and (shown.back() == ' ' or shown.back() == '\n'))
            {
                shown.pop_back();
            }
            if (line == lines - 1 and next < end)
            {
                clipped = true;
                shown += "...";
                while (shown.size() > 3 and ImGui::CalcTextSize(shown.c_str()).x > width)
                {
                    shown.erase(shown.size() - 4, 1);
                }
            }
            drawing->AddText(ImVec2(at.x, at.y + static_cast<float>(line) * step), ink, shown.c_str());
            from = next;
        }
        if (clipped)
        {
            ImGui::SetItemTooltip("%s", text);
        }
    }

    void note(char const* text)
    {
        ImGui::PushTextWrapPos(0.0f);
        muted(text);
        ImGui::PopTextWrapPos();
    }

    void heading(char const* text)
    {
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.2f);
        ImGui::TextUnformatted(text);
        ImGui::PopFont();
    }

    void big(char const* text, ImU32 colour)
    {
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 2.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, colour);
        ImGui::TextUnformatted(text);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }

    void page_header(char const* title, char const* lead)
    {
        heading(title);
        note(lead);
        ImGui::Separator();
    }

    void section(char const* title, char const* aside)
    {
        ImGui::Spacing();
        ImGui::TextUnformatted(title);
        if (aside != nullptr)
        {
            ImGui::SameLine();
            muted(aside);
        }
        ImGui::Spacing();
    }

    void row(char const* label, bool off)
    {
        ImU32 shade = colour::MUTED;
        if (off)
        {
            shade = colour::DIM;
        }
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, shade);
        ImGui::TextUnformatted(label);
        ImGui::PopStyleColor();
        ImGui::SameLine(scaled(LABEL_WIDTH));
        float margin = FLT_MIN;
        if (box_.open)
        {
            margin = scaled(8.0f);
        }
        ImGui::SetNextItemWidth(-margin);
    }

    void end_row(char const* genicam)
    {
        if (expert_ and genicam != nullptr)
        {
            ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 0.9f);
            ImGui::PushStyleColor(ImGuiCol_Text, colour::DIM);
            ImGui::TextUnformatted(genicam);
            ImGui::PopStyleColor();
            ImGui::PopFont();
        }
    }

    void half_row()
    {
        ImGui::SameLine();
        float const from = scaled(LABEL_WIDTH);
        float const to = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX((from + to + ImGui::GetStyle().ItemSpacing.x) / 2.0f);
    }

    bool checkbox(char const* label, bool* value)
    {
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        ImGui::PushStyleColor(ImGuiCol_Border, colour::DIM);
        bool const changed = ImGui::Checkbox(label, value);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        return changed;
    }

    bool slider(char const* id, double& value, double min, double max, int decimals, std::string const& unit, ImGuiSliderFlags flags)
    {
        bool const changed = begin_slider(id, ImGuiDataType_Double, &value, &min, &max, flags);
        if (changed)
        {
            double const steps = std::pow(10.0, decimals);
            value = std::clamp(std::round(value * steps) / steps, min, max);
        }
        end_slider(std::format("{:.{}f} {}", value, decimals, unit));
        return changed;
    }

    bool slider(char const* id, int64_t& value, int64_t min, int64_t max, std::string const& unit)
    {
        bool const changed = begin_slider(id, ImGuiDataType_S64, &value, &min, &max, ImGuiSliderFlags_None);
        end_slider(std::format("{} {}", value, unit));
        return changed;
    }

    bool advanced(char const* id, char const* label)
    {
        if (mode_changed_)
        {
            ImGui::SetNextItemOpen(expert_, ImGuiCond_Always);
        }
        ImGui::PushID(id);
        ImGui::PushStyleColor(ImGuiCol_Text, colour::MUTED);
        bool const open = ImGui::TreeNodeEx(label, ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth);
        ImGui::PopStyleColor();
        ImGui::PopID();
        return open;
    }

    void begin_box(Tone tone, bool full_width)
    {
        assert(not box_.open);
        box_.open = true;
        box_.tone = tone;
        box_.full_width = full_width;
        box_.splitter.Split(ImGui::GetWindowDrawList(), 2);
        box_.splitter.SetCurrentChannel(ImGui::GetWindowDrawList(), 1);
        float const padding = scaled(8.0f);
        box_.right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        ImGui::BeginGroup();
        ImGui::Dummy(ImVec2(0.0f, padding - ImGui::GetStyle().ItemSpacing.y));
        ImGui::Indent(padding);
        ImGui::PushTextWrapPos(ImGui::GetCursorPos().x + ImGui::GetContentRegionAvail().x - 2.0f * padding);
        ImGui::PushStyleColor(ImGuiCol_Text, tone_colours(tone).text);
    }

    void end_box()
    {
        assert(box_.open);
        float const padding = scaled(8.0f);
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
        ImGui::Unindent(padding);
        ImGui::Dummy(ImVec2(0.0f, padding - ImGui::GetStyle().ItemSpacing.y));
        ImGui::EndGroup();
        ImDrawList* drawing = ImGui::GetWindowDrawList();
        ImVec2 const min = ImGui::GetItemRectMin();
        ImVec2 max(box_.right, ImGui::GetItemRectMax().y);
        if (not box_.full_width)
        {
            max.x = ImGui::GetItemRectMax().x + padding;
        }
        Colours const colours = tone_colours(box_.tone);
        box_.splitter.SetCurrentChannel(drawing, 0);
        drawing->AddRectFilled(min, max, colours.fill, scaled(6.0f));
        drawing->AddRect(min, max, colours.border, scaled(6.0f));
        box_.splitter.Merge(drawing);
        box_.open = false;
    }

    void info(char const* text, int lines)
    {
        begin_box(Tone::busy);
        fixed_text(text, lines, ImGui::GetColorU32(ImGuiCol_Text));
        end_box();
    }

    bool segment(char const* label, bool selected, char const* tooltip, char const* reason)
    {
        if (selected)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, colour::ACCENT2);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, colour::ACCENT2);
            ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 255, 255, 255));
        }
        else
        {
            ImGui::PushStyleColor(ImGuiCol_Button, colour::PANEL);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, colour::PANEL3);
            ImGui::PushStyleColor(ImGuiCol_Text, colour::MUTED);
        }
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(scaled(9.0f), scaled(3.0f)));
        ImGui::BeginDisabled(reason != nullptr);
        bool const clicked = ImGui::Button(label);
        ImGui::EndDisabled();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);
        if (reason != nullptr)
        {
            ImGui::SetItemTooltip("%s", reason);
        }
        else if (tooltip != nullptr)
        {
            ImGui::SetItemTooltip("%s", tooltip);
        }
        return clicked and reason == nullptr;
    }

    bool rail_button(char const* label, Icon icon, bool selected, Tone badge)
    {
        ImVec2 const size(ImGui::GetContentRegionAvail().x, scaled(54.0f));
        ImVec2 const at = ImGui::GetCursorScreenPos();
        bool const clicked = ImGui::InvisibleButton(label, size);
        bool const hovered = ImGui::IsItemHovered();
        ImDrawList* drawing = ImGui::GetWindowDrawList();
        ImVec2 const end(at.x + size.x, at.y + size.y);
        if (selected or hovered)
        {
            drawing->AddRectFilled(at, end, colour::PANEL3, scaled(6.0f));
        }
        if (selected)
        {
            drawing->AddRectFilled(ImVec2(at.x - scaled(4.0f), at.y + scaled(8.0f)), ImVec2(at.x - scaled(1.0f), end.y - scaled(8.0f)),
                                   colour::ACCENT, scaled(2.0f));
        }
        ImU32 ink = colour::MUTED;
        if (selected or hovered)
        {
            ink = colour::INK;
        }
        float const unit = scaled(22.0f) / 24.0f;
        draw_icon(drawing, icon, ImVec2(at.x + (size.x - 24.0f * unit) / 2.0f, at.y + scaled(6.0f)), unit, ink);
        float const font = ImGui::GetStyle().FontSizeBase * 0.9f;
        ImGui::PushFont(nullptr, font);
        ImVec2 const text = ImGui::CalcTextSize(label);
        drawing->AddText(ImVec2(at.x + (size.x - text.x) / 2.0f, end.y - text.y - scaled(6.0f)), ink, label);
        ImGui::PopFont();
        if (badge != Tone::idle)
        {
            drawing->AddCircleFilled(ImVec2(end.x - scaled(12.0f), at.y + scaled(9.0f)), scaled(4.0f), tone_colour(badge));
        }
        return clicked;
    }
}
