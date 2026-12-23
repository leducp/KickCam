#ifndef KICKCAM_TOOLS_UI_THEME_H
#define KICKCAM_TOOLS_UI_THEME_H

#include <cstdint>
#include <span>
#include <string>
#include <type_traits>

#include "imgui.h"

namespace kickcam::ui
{
    namespace colour
    {
        constexpr ImU32 BACKGROUND = IM_COL32(13, 15, 18, 255);
        constexpr ImU32 VIEW = IM_COL32(11, 12, 14, 255);
        constexpr ImU32 BAR = IM_COL32(18, 20, 23, 255);
        constexpr ImU32 PANEL = IM_COL32(22, 25, 29, 255);
        constexpr ImU32 PANEL2 = IM_COL32(28, 32, 36, 255);
        constexpr ImU32 PANEL3 = IM_COL32(37, 42, 48, 255);
        constexpr ImU32 SELECTED = IM_COL32(29, 51, 82, 255);
        constexpr ImU32 LINE = IM_COL32(47, 53, 60, 255);
        constexpr ImU32 INK = IM_COL32(232, 234, 237, 255);
        constexpr ImU32 MUTED = IM_COL32(163, 171, 182, 255);
        constexpr ImU32 DIM = IM_COL32(111, 119, 129, 255);
        constexpr ImU32 ACCENT = IM_COL32(90, 162, 255, 255);
        constexpr ImU32 ACCENT2 = IM_COL32(44, 107, 208, 255);
        constexpr ImU32 OK = IM_COL32(76, 195, 138, 255);
        constexpr ImU32 WARN = IM_COL32(242, 169, 59, 255);
        constexpr ImU32 BAD = IM_COL32(255, 111, 97, 255);
        constexpr ImU32 EXCELLENT = IM_COL32(56, 182, 201, 255);
        constexpr ImU32 GOOD = OK;
        constexpr ImU32 VISIBLE = WARN;
        constexpr ImU32 POOR = BAD;
    }

    ImVec4 vec(ImU32 colour);

    // Fonts, colours and shapes of the design. Sizes are multiplied by scale.
    void apply_theme(float scale);
    float scaled(float size);

    enum class Tone
    {
        idle,
        ok,
        warn,
        bad,
        busy,
    };

    ImU32 tone_colour(Tone tone);

    // In Expert mode, rows show the GenICam name under the label and Advanced sections open.
    void set_expert(bool expert, bool changed);
    bool expert();

    enum class Look
    {
        plain,
        primary,
        go,
        stop,
        ghost,
    };

    // Greyed with reason as its tooltip when reason is set, then never clicked.
    // A width above zero is the button's width, whatever its label.
    bool button(char const* label, Look look = Look::plain, char const* reason = nullptr, char const* tooltip = nullptr, float width = 0.0f);
    bool small_button(char const* label, Look look = Look::plain, char const* reason = nullptr, char const* tooltip = nullptr,
                      float width = 0.0f);

    // Pair each begin_greyed with end_greyed: the reason becomes the last item's tooltip.
    void begin_greyed(char const* reason);
    void end_greyed(char const* reason);

    // Moves the cursor so that width fits at the right end of the line.
    void align_right(float width);
    void dot(Tone tone);
    bool pill(char const* text, Tone tone, bool clickable = false);
    void muted(char const* text);
    // Fixed width, for text that lines up in columns or changes in place.
    void mono(char const* text, ImU32 ink = colour::INK);
    float mono_width(char const* text);
    // Wrapped text in exactly lines text lines of height. What does not fit ends with "..." and shows whole as a tooltip.
    void fixed_text(char const* text, int lines, ImU32 ink = colour::MUTED);
    void note(char const* text);
    void heading(char const* text);
    void big(char const* text, ImU32 colour);

    // Panel page header, sections and rows. A row's control fills the rest of the line.
    void page_header(char const* title, char const* lead);
    void section(char const* title, char const* aside = nullptr);
    void row(char const* label, bool off = false);
    void end_row(char const* genicam = nullptr);
    // Moves to the second half of the row's control, so that the pairs of successive rows line up.
    void half_row();
    bool checkbox(char const* label, bool* value);
    // The value, rounded to decimals, and its unit stand right of the slider: the handle would cover them on it.
    bool slider(char const* id, double& value, double min, double max, int decimals, std::string const& unit = {},
                ImGuiSliderFlags flags = ImGuiSliderFlags_None);
    bool slider(char const* id, int64_t& value, int64_t min, int64_t max, std::string const& unit = {});
    // Closed in Beginner mode and open in Expert mode, until the user toggles it. Its content needs no pop.
    bool advanced(char const* id, char const* label = "Advanced");

    // A coloured box around what is drawn between begin and end, as wide as the window or as its content. Idle is the
    // dark translucent box of the image overlays.
    void begin_box(Tone tone, bool full_width = true);
    void end_box();
    void info(char const* text, int lines = 2);

    template<typename E>
    struct Choice
    {
        E value;
        char const* label;
        char const* tooltip{nullptr};
        char const* reason{nullptr}; // greys this choice alone
    };

    // Draws a segment; true when clicked.
    bool segment(char const* label, bool selected, char const* tooltip, char const* reason);

    // A row of mutually exclusive buttons. Reason greys them all. True when value changed.
    template<typename E>
    bool segmented(char const* id, std::type_identity_t<std::span<Choice<E> const>> choices, E& value, char const* reason = nullptr)
    {
        bool changed = false;
        ImGui::PushID(id);
        ImGui::BeginGroup();
        for (Choice<E> const& choice : choices)
        {
            if (&choice != choices.data())
            {
                ImGui::SameLine(0.0f, scaled(2.0f));
            }
            char const* why = choice.reason;
            if (reason != nullptr)
            {
                why = reason;
            }
            if (segment(choice.label, choice.value == value, choice.tooltip, why) and choice.value != value)
            {
                value = choice.value;
                changed = true;
            }
        }
        ImGui::EndGroup();
        ImGui::PopID();
        return changed;
    }

    // A drop-down of the choices, each with its tooltip. Reason greys it all. True when value changed.
    template<typename E>
    bool combo(char const* id, std::type_identity_t<std::span<Choice<E> const>> choices, E& value, char const* reason = nullptr)
    {
        Choice<E> const* current = nullptr;
        for (Choice<E> const& choice : choices)
        {
            if (choice.value == value)
            {
                current = &choice;
            }
        }
        char const* shown = "";
        if (current != nullptr)
        {
            shown = current->label;
        }
        bool changed = false;
        begin_greyed(reason);
        if (ImGui::BeginCombo(id, shown))
        {
            for (Choice<E> const& choice : choices)
            {
                begin_greyed(choice.reason);
                if (ImGui::Selectable(choice.label, choice.value == value) and choice.value != value)
                {
                    value = choice.value;
                    changed = true;
                }
                end_greyed(choice.reason);
                if (choice.reason == nullptr and choice.tooltip != nullptr)
                {
                    ImGui::SetItemTooltip("%s", choice.tooltip);
                }
            }
            ImGui::EndCombo();
        }
        end_greyed(reason);
        if (reason == nullptr and current != nullptr and current->tooltip != nullptr)
        {
            ImGui::SetItemTooltip("%s", current->tooltip);
        }
        return changed;
    }

    enum class Icon
    {
        camera,
        palette,
        monitor,
        activity,
    };

    bool rail_button(char const* label, Icon icon, bool selected, Tone badge);
}

#endif
