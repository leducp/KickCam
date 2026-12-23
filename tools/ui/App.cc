#include "App.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <span>
#include <string>
#include <vector>

#include "imgui.h"

#include "kickcam/version.h"

#include <portable-file-dialogs.h>

#include "Calibration.h"
#include "Embedded.h"
#include "Labels.h"
#include "Theme.h"

namespace kickcam::ui
{
    namespace
    {
        constexpr std::size_t RECENT = 5;
        constexpr auto OPENING_BUDGET = std::chrono::milliseconds{15}; // of a GUI frame
        constexpr auto OPENING_TIMEOUT = std::chrono::seconds{15};
        constexpr float CLIPPED_BAD = 0.3f; // percent

        constexpr std::array<Choice<Compare>, 3> COMPARE{{
            {Compare::calibrated, "Calibrated"},
            {Compare::split, "Split", "Drag the line on the image."},
            {Compare::uncalibrated, "Uncalibrated"},
        }};

        constexpr std::array<Choice<HistogramView>, 2> HISTOGRAM_VIEWS{{
            {HistogramView::luma, "Luma"},
            {HistogramView::rgb, "RGB + luma", "Red, green and blue curves over the luminance."},
        }};

        constexpr std::array<Choice<Mode>, 2> MODES{{
            {Mode::beginner, "Beginner", "Essential controls, plain names."},
            {Mode::expert, "Expert", "All controls open, GenICam names shown."},
        }};

        uint32_t dimension(genapi::NodeMap& features, char const* largest, char const* current)
        {
            for (char const* name : {largest, current})
            {
                auto* node = features.get<genapi::Integer>(name);
                if (node == nullptr)
                {
                    continue;
                }
                auto value = node->get();
                if (value and *value >= 1 and *value <= UINT32_MAX)
                {
                    return static_cast<uint32_t>(*value);
                }
            }
            return 1;
        }

        void bar_separator()
        {
            ImGui::SameLine();
            ImVec2 const at = ImGui::GetCursorScreenPos();
            float const height = ImGui::GetTextLineHeight();
            ImGui::GetWindowDrawList()->AddLine(at, ImVec2(at.x, at.y + height), colour::LINE);
            ImGui::Dummy(ImVec2(1.0f, height));
            ImGui::SameLine();
        }

        void vertical_separator()
        {
            ImVec2 const at = ImGui::GetCursorScreenPos();
            float const height = ImGui::GetFrameHeight();
            ImGui::GetWindowDrawList()->AddLine(ImVec2(at.x + scaled(4.0f), at.y), ImVec2(at.x + scaled(4.0f), at.y + height), colour::LINE);
            ImGui::Dummy(ImVec2(scaled(9.0f), height));
        }

        bool begin_modal(char const* name, float width)
        {
            if (not ImGui::IsPopupOpen(name))
            {
                ImGui::OpenPopup(name);
            }
            ImGuiViewport const* viewport = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
            if (width > 0.0f)
            {
                ImGui::SetNextWindowSize(ImVec2(width, 0.0f));
            }
            ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(FLT_MAX, viewport->WorkSize.y * 0.9f));
            return ImGui::BeginPopupModal(name, nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize);
        }

        // Call right after begin_modal: a field being edited takes Esc for itself, and is no longer active once drawn.
        bool escaped()
        {
            return ImGui::IsKeyPressed(ImGuiKey_Escape, false) and not ImGui::IsAnyItemActive();
        }

        std::string basename(std::string const& path)
        {
            return std::filesystem::path{path}.filename().string();
        }

        Tone tone_of(Level level)
        {
            switch (level)
            {
                case Level::info:    { return Tone::ok; }
                case Level::warning: { return Tone::warn; }
                case Level::error:   { return Tone::bad; }
            }
            return Tone::idle;
        }

        char const* level_name(Level level)
        {
            switch (level)
            {
                case Level::info:    { return "info"; }
                case Level::warning: { return "warning"; }
                case Level::error:   { return "error"; }
            }
            return "";
        }
    }

    Health health_of(Session const& session)
    {
        switch (session.flow())
        {
            case Flow::stopped:   { return {Tone::idle, "Not streaming"}; }
            case Flow::lost:      { return {Tone::bad, "Camera lost"}; }
            case Flow::waiting:   { return {Tone::busy, "Waiting for the first frame"}; }
            case Flow::not_shown: { return {Tone::bad, "Frame received, not shown"}; }
            case Flow::stalled:   { return {Tone::warn, std::format("No frame for {:.0f} s", session.frame_age())}; }
            case Flow::flowing:   { break; }
        }
        if (not session.health().empty())
        {
            return {Tone::warn, std::format("Losing frames: {}", session.health())};
        }
        return {Tone::ok, "Healthy"};
    }

    App::App(GuiApp& gui, Display& display, Display& plain, CameraOptions options, milliseconds timeout)
        : gui_{gui}
        , display_{display}
        , plain_{plain}
        , options_{std::move(options)}
        , picker_{timeout}
    {
        apply_theme(gui_.scale());
        // Keyboard navigation activates the focused widget on Space, which starts and stops the stream here.
        ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
        if (auto vulkan = processing::Selector::create(processing::Backend::vulkan, 64, 64); not vulkan)
        {
            vulkan_refusal_ = std::format("No Vulkan device here: {}.", vulkan.error().message());
        }
    }

    App::~App() = default;

    void App::show_picker()
    {
        modal_ = Modal::picker;
    }

    void App::quit()
    {
        leave(Leaving::quit);
    }

    void App::open(Launch launch)
    {
        if (session_ and session_->launch().found.spec == launch.found.spec)
        {
            end_session();
        }
        auto opening = AnyCamera::open(launch.found.spec, launch.options);
        if (not opening)
        {
            fail_open(std::move(launch), opening.error().message());
            return;
        }
        opening_ = std::move(*opening);
        opening_launch_ = std::move(launch);
        opening_since_ = steady_clock::now();
    }

    bool App::frame()
    {
        set_expert(mode_ == Mode::expert, mode_changed_);
        mode_changed_ = false;
        step_opening();
        poll();
        shortcuts();
        if (ImGui::BeginMenuBar())
        {
            menu_bar();
            ImGui::EndMenuBar();
        }
        toolbar();
        body();
        status_bar();
        modals();
        dialogs();
        return not quit_;
    }

    void App::step_opening()
    {
        if (not opening_)
        {
            return;
        }
        auto const deadline = steady_clock::now() + OPENING_BUDGET;
        while (opening_ and steady_clock::now() < deadline and opening_->ready_at() <= steady_clock::now())
        {
            auto opened = opening_->step();
            if (not opened and opened.error() == Errc::again)
            {
                continue;
            }
            opening_.reset();
            if (not opened)
            {
                fail_open(std::move(opening_launch_), opened.error().message());
                return;
            }
            end_session();
            genapi::NodeMap& features = (*opened)->features();
            uint32_t const width = dimension(features, "WidthMax", "Width");
            uint32_t const height = dimension(features, "HeightMax", "Height");
            for (Display* display : {&display_, &plain_})
            {
                if (auto reserved = display->reserve(width, height); not reserved)
                {
                    fail_open(std::move(opening_launch_), std::format("display: {}", reserved.error()));
                    return;
                }
            }
            failed_reopen_.reset();
            session_ = std::make_unique<Session>(opening_launch_, std::move(*opened), display_, plain_, log_);
            ++sessions_;
            log_.info(std::format("Opened {} ({}, {}).", session_->name(), session_->transport(), session_->address()));
            features_.invalidate();
            live_.fit();
            compare_ = Compare::calibrated;
            if (opening_launch_.start)
            {
                session_->start();
            }
            return;
        }
        if (opening_ and steady_clock::now() - opening_since_ > OPENING_TIMEOUT)
        {
            opening_.reset();
            fail_open(std::move(opening_launch_), std::format("no answer within {} s", OPENING_TIMEOUT.count()));
        }
    }

    void App::fail_open(Launch launch, std::string const& reason)
    {
        std::string text = std::format("Cannot open {}: {}", launch.found.spec, reason);
        if (launch.carried)
        {
            text = std::format("Reopen of {} with the new packet size failed: {}. Open it again from this list: the parameter "
                               "file, unsaved changes and refused writes come back with it.", launch.found.spec, reason);
            failed_reopen_ = std::move(launch);
        }
        log_.error(text);
        picker_.set_message(text);
        show_picker();
    }

    void App::poll()
    {
        if (not session_)
        {
            return;
        }
        if (not session_->calibrated())
        {
            compare_ = Compare::calibrated;
        }
        if (not session_->streaming())
        {
            picking_ = false;
        }
        bool const wizard_shown = calibration_open_ and tab_ == Tab::calibration;
        Step const step = wizard_.step();
        session_->set_compare((tab_ == Tab::live and compare_ != Compare::calibrated) or wizard_shown);
        session_->set_looking(wizard_shown and (step == Step::frame or step == Step::exposure));
        session_->poll();
        if (session_->take_fitted())
        {
            wizard_.set_fitted(true);
            if (calibration_open_)
            {
                wizard_.go(Step::results);
            }
            result_compare_ = Compare::split;
        }
        if (session_->take_next() == Next::reopen)
        {
            Launch launch = session_->launch();
            open(std::move(launch));
        }
    }

    Compare App::compare_shown() const
    {
        if (not session_->calibrated())
        {
            return Compare::uncalibrated;
        }
        return compare_;
    }

    char const* App::no_camera() const
    {
        if (opening_)
        {
            return "The camera is opening.";
        }
        if (not session_)
        {
            return "Open a camera first.";
        }
        return nullptr;
    }

    char const* App::calibrate_reason() const
    {
        if (char const* reason = no_camera())
        {
            return reason;
        }
        std::optional<processing::Layout> const layout = session_->layout();
        if (not layout)
        {
            return "Start the stream: calibration needs Bayer frames, and no frame shows the format yet.";
        }
        if (*layout != processing::Layout::bayer)
        {
            return "Colour calibration needs Bayer frames: choose a Bayer pixel format or another source.";
        }
        return nullptr;
    }

    char const* App::start_reason() const
    {
        if (char const* reason = no_camera())
        {
            return reason;
        }
        return session_->start_blocked();
    }

    void App::start_stop()
    {
        if (start_reason() != nullptr)
        {
            return;
        }
        if (session_->acquiring())
        {
            session_->stop();
        }
        else
        {
            session_->start();
        }
    }

    void App::shortcuts()
    {
        if (modal_ != Modal::none)
        {
            return;
        }
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_O))
        {
            show_picker();
        }
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Q))
        {
            quit();
        }
        if (session_)
        {
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S))
            {
                save();
            }
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S))
            {
                choose_file(Purpose::save_as);
            }
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_L))
            {
                load();
            }
            if (ImGui::IsKeyChordPressed(ImGuiKey_F12) and snapshot_reason() == nullptr)
            {
                snapshot();
            }
            if (ImGui::IsKeyChordPressed(ImGuiMod_Shift | ImGuiKey_F12) and snapshot_reason() == nullptr)
            {
                choose_file(Purpose::snapshot);
            }
        }
        if (ImGui::GetIO().WantTextInput)
        {
            return;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Space, false))
        {
            start_stop();
        }
        if (ImGui::IsKeyPressed(ImGuiKey_F1, false))
        {
            select_tab_ = Tab::live;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_F2, false))
        {
            select_tab_ = Tab::features;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_F3, false) and (calibration_open_ or calibrate_reason() == nullptr))
        {
            open_calibration();
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        {
            live_.fit();
        }
    }

    void App::menu_bar()
    {
        bool const camera = session_ != nullptr;
        if (ImGui::BeginMenu("File"))
        {
            if (ImGui::MenuItem("Open camera...", "Ctrl+O"))
            {
                show_picker();
            }
            if (ImGui::MenuItem("Close camera", nullptr, false, camera))
            {
                leave(Leaving::close);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Save parameters", "Ctrl+S", false, camera))
            {
                save();
            }
            if (ImGui::MenuItem("Save parameters as...", "Ctrl+Shift+S", false, camera))
            {
                choose_file(Purpose::save_as);
            }
            if (ImGui::MenuItem("Load parameters...", "Ctrl+L", false, camera))
            {
                load();
            }
            char const* snap = snapshot_reason();
            if (ImGui::MenuItem("Snapshot", "F12", false, snap == nullptr))
            {
                snapshot();
            }
            if (snap != nullptr)
            {
                ImGui::SetItemTooltip("%s", snap);
            }
            if (ImGui::MenuItem("Snapshot to...", "Shift+F12", false, snap == nullptr))
            {
                choose_file(Purpose::snapshot);
            }
            if (snap != nullptr)
            {
                ImGui::SetItemTooltip("%s", snap);
            }
            ImGui::Separator();
            if (ImGui::BeginMenu("Recent", camera and not recent_.empty()))
            {
                for (std::string const& path : recent_)
                {
                    if (ImGui::MenuItem(path.c_str()))
                    {
                        prepare_load(path);
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Quit", "Ctrl+Q"))
            {
                quit();
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View"))
        {
            if (ImGui::MenuItem("Live view", "F1"))
            {
                select_tab_ = Tab::live;
            }
            if (ImGui::MenuItem("Features", "F2"))
            {
                select_tab_ = Tab::features;
            }
            char const* calibrate = calibrate_reason();
            if (calibration_open_)
            {
                calibrate = nullptr;
            }
            if (ImGui::MenuItem("Colour calibration", "F3", false, calibrate == nullptr))
            {
                open_calibration();
            }
            if (calibrate != nullptr)
            {
                ImGui::SetItemTooltip("%s", calibrate);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Beginner mode", nullptr, mode_ == Mode::beginner) and mode_ != Mode::beginner)
            {
                mode_ = Mode::beginner;
                mode_changed_ = true;
            }
            if (ImGui::MenuItem("Expert mode", nullptr, mode_ == Mode::expert) and mode_ != Mode::expert)
            {
                mode_ = Mode::expert;
                mode_changed_ = true;
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Log"))
            {
                select_tab_ = Tab::log;
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Camera"))
        {
            char const* label = "Start";
            if (camera and session_->acquiring())
            {
                label = "Stop";
            }
            if (ImGui::MenuItem(label, "Space", false, start_reason() == nullptr))
            {
                start_stop();
            }
            char const* calibrate = calibrate_reason();
            if (ImGui::MenuItem("Calibrate colour...", nullptr, false, calibrate == nullptr))
            {
                open_calibration();
            }
            if (calibrate != nullptr)
            {
                ImGui::SetItemTooltip("%s", calibrate);
            }
            if (ImGui::MenuItem("Reset colour", nullptr, false, camera and session_->calibrated()))
            {
                session_->reset_colour();
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Help"))
        {
            if (ImGui::MenuItem("Mouse and keys"))
            {
                modal_ = Modal::keys;
            }
            if (ImGui::MenuItem("About KickCam UI"))
            {
                modal_ = Modal::about;
            }
            if (ImGui::MenuItem("Licences"))
            {
                modal_ = Modal::licences;
            }
            ImGui::EndMenu();
        }
    }

    void App::toolbar()
    {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, colour::PANEL2);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(scaled(10.0f), scaled(8.0f)));
        float const height = ImGui::GetFrameHeight() + scaled(16.0f);
        ImGui::BeginChild("toolbar", ImVec2(0.0f, height), ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        camera_chip();
        ImGui::SameLine();
        bool const acquiring = session_ != nullptr and session_->acquiring();
        if (acquiring)
        {
            if (button("Stop", Look::stop, start_reason(), "Stop acquisition (Space)."))
            {
                start_stop();
            }
        }
        else if (button("Start", Look::go, start_reason(), "Start acquisition (Space)."))
        {
            start_stop();
        }
        ImGui::SameLine();
        if (button("Snapshot", Look::plain, snapshot_reason(), "The next frame, raw with its settings and as shown (F12)."))
        {
            snapshot();
        }
        ImGui::SameLine();
        vertical_separator();
        ImGui::SameLine();
        file_box();
        ImGui::SameLine();
        float const modes = ImGui::CalcTextSize("Beginner").x + ImGui::CalcTextSize("Expert").x + scaled(4.0f * 9.0f + 4.0f);
        align_right(modes);
        if (segmented<Mode>("mode", MODES, mode_))
        {
            mode_changed_ = true;
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    }

    void App::camera_chip()
    {
        Tone tone = Tone::idle;
        std::string name = "Open a camera...";
        std::string where;
        std::string state;
        if (opening_)
        {
            tone = Tone::busy;
            name = name_of(opening_launch_.found.info);
            where = transport_of(opening_launch_.found.spec);
            state = "Opening";
        }
        else if (session_)
        {
            name = session_->name();
            where = std::format("{}  {}", session_->transport(), session_->address());
            state = "Stopped";
            if (session_->streaming())
            {
                tone = Tone::ok;
                state = "Streaming";
            }
            else if (session_->changing() and session_->acquiring())
            {
                tone = Tone::busy;
                state = "Starting";
            }
            else if (session_->changing())
            {
                tone = Tone::busy;
                state = "Stopping";
            }
        }
        float const padding = scaled(10.0f);
        float const gap = scaled(8.0f);
        float const dot_size = scaled(9.0f);
        float width = padding + dot_size + gap + ImGui::CalcTextSize(name.c_str()).x + padding;
        if (not where.empty())
        {
            width += gap + ImGui::CalcTextSize(where.c_str()).x + gap + ImGui::CalcTextSize(state.c_str()).x;
        }
        ImVec2 const size(width, ImGui::GetFrameHeight());
        ImVec2 const at = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##camera", size))
        {
            show_picker();
        }
        ImGui::SetItemTooltip("Choose another camera (Ctrl+O).");
        bool const hovered = ImGui::IsItemHovered();
        ImDrawList* drawing = ImGui::GetWindowDrawList();
        ImVec2 const end(at.x + size.x, at.y + size.y);
        drawing->AddRectFilled(at, end, colour::PANEL3, scaled(6.0f));
        ImU32 border = colour::LINE;
        if (hovered)
        {
            border = IM_COL32(71, 80, 90, 255);
        }
        drawing->AddRect(at, end, border, scaled(6.0f));
        float const middle = at.y + size.y / 2.0f;
        float x = at.x + padding;
        drawing->AddCircleFilled(ImVec2(x + dot_size / 2.0f, middle), dot_size / 2.0f, tone_colour(tone));
        x += dot_size + gap;
        float const text_y = middle - ImGui::GetTextLineHeight() / 2.0f;
        drawing->AddText(ImVec2(x, text_y), colour::INK, name.c_str());
        x += ImGui::CalcTextSize(name.c_str()).x + gap;
        if (not where.empty())
        {
            drawing->AddText(ImVec2(x, text_y), colour::MUTED, where.c_str());
            x += ImGui::CalcTextSize(where.c_str()).x + gap;
            drawing->AddText(ImVec2(x, text_y), colour::MUTED, state.c_str());
        }
    }

    void App::file_box()
    {
        char const* reason = no_camera();
        ImGui::AlignTextToFramePadding();
        muted("Parameters");
        ImGui::SameLine();
        if (session_)
        {
            std::string const name = basename(session_->file());
            if (ImGui::Selectable(name.c_str(), false, ImGuiSelectableFlags_None, ImGui::CalcTextSize(name.c_str())))
            {
                choose_file(Purpose::save_as);
            }
            ImGui::SetItemTooltip("%s\nClick to save under another name.", std::filesystem::absolute(session_->file()).string().c_str());
            ImGui::SameLine();
            if (auto const& partial = session_->partial_load())
            {
                std::string const loaded = std::format("partly loaded, {} of {}", partial->written, partial->total);
                ImGui::TextColored(vec(colour::WARN), "%s", loaded.c_str());
                std::string failed = "The camera refused:";
                for (std::string const& feature : partial->failed)
                {
                    failed += "\n" + feature;
                }
                failed += "\nThe camera differs from the file until a save or a complete load.";
                ImGui::SetItemTooltip("%s", failed.c_str());
            }
            else if (session_->dirty())
            {
                ImGui::TextColored(vec(colour::WARN), "unsaved changes");
                ImGui::SetItemTooltip("The camera or the colour calibration changed since the last save or load.");
            }
            else if (session_->saved_at())
            {
                char const* done = "saved";
                if (session_->loaded())
                {
                    done = "loaded";
                }
                std::string const saved = std::format("{} {}", done, clock_time(*session_->saved_at()).substr(0, 5));
                muted(saved.c_str());
            }
            else
            {
                muted("never saved");
            }
            ImGui::SameLine();
        }
        if (small_button("Save", Look::plain, reason, "Save to this file (Ctrl+S). Works while streaming."))
        {
            save();
        }
        ImGui::SameLine();
        if (small_button("Save as...", Look::plain, reason, "Choose a file in the system dialog."))
        {
            choose_file(Purpose::save_as);
        }
        ImGui::SameLine();
        char const* load_tip = "Load the parameters into the camera: the differences show first.";
        if (session_ and session_->locked())
        {
            load_tip = "Stops the stream, loads, then starts it again: the differences show first.";
        }
        if (small_button("Load...", Look::plain, reason, load_tip))
        {
            load();
        }
    }

    void App::body()
    {
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y);
        float const status = ImGui::GetTextLineHeight() + scaled(10.0f);
        ImGui::BeginChild("body", ImVec2(0.0f, ImGui::GetContentRegionAvail().y - status), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

        ImGui::PushStyleColor(ImGuiCol_ChildBg, colour::BAR);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(scaled(6.0f), scaled(6.0f)));
        ImGui::BeginChild("rail", ImVec2(scaled(68.0f), 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding);
        Tone colour_badge = Tone::idle;
        Tone stream_badge = Tone::idle;
        if (session_ and session_->calibrated())
        {
            colour_badge = Tone::ok;
        }
        if (session_)
        {
            Tone const tone = health_of(*session_).tone;
            if (tone == Tone::warn or tone == Tone::bad)
            {
                stream_badge = tone;
            }
        }
        struct Item
        {
            Page page;
            char const* label;
            Icon icon;
            Tone badge;
        };
        std::array const items{Item{Page::capture, "Capture", Icon::camera, Tone::idle}, Item{Page::colour, "Colour", Icon::palette, colour_badge},
                               Item{Page::display, "Display", Icon::monitor, Tone::idle},
                               Item{Page::stream, "Stream", Icon::activity, stream_badge}};
        bool const calibrating = tab_ == Tab::calibration;
        Page shown = page_;
        if (calibrating)
        {
            shown = Page::colour;
        }
        for (Item const& item : items)
        {
            if (rail_button(item.label, item.icon, shown == item.page, item.badge))
            {
                page_ = item.page;
                if (calibrating)
                {
                    select_tab_ = Tab::live;
                }
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        ImGui::SameLine(0.0f, 0.0f);

        // The wizard has its own controls, and a setting changed while it measures would spoil the fit.
        if (not calibrating)
        {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, colour::PANEL);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(scaled(14.0f), scaled(10.0f)));
            ImGui::BeginChild("panel", ImVec2(scaled(376.0f), 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
            panel();
            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
            ImGui::SameLine(0.0f, 0.0f);
        }

        ImGui::BeginChild("centre", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        centre();
        ImGui::EndChild();

        ImGui::EndChild();
    }

    void App::panel()
    {
        switch (page_)
        {
            case Page::capture: { capture_page(); break; }
            case Page::colour:  { colour_page(); break; }
            case Page::display: { display_page(); break; }
            case Page::stream:  { stream_page(); break; }
        }
    }

    void App::centre()
    {
        if (session_)
        {
            session_->set_hover(std::nullopt);
            session_->set_histogram_area(std::nullopt);
        }
        ImGui::SetCursorPos(ImVec2(scaled(8.0f), scaled(6.0f)));
        if (ImGui::BeginTabBar("centre"))
        {
            auto flags = [&](Tab tab)
            {
                ImGuiTabItemFlags selected = ImGuiTabItemFlags_None;
                if (select_tab_ == tab)
                {
                    selected = ImGuiTabItemFlags_SetSelected;
                }
                return selected;
            };
            if (ImGui::BeginTabItem("Live view", nullptr, flags(Tab::live)))
            {
                tab_ = Tab::live;
                live_tab();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Features", nullptr, flags(Tab::features)))
            {
                tab_ = Tab::features;
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(scaled(12.0f), scaled(10.0f)));
                ImGui::BeginChild("features", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding);
                if (session_)
                {
                    if (features_.draw(*session_, log_))
                    {
                        session_->changed();
                    }
                }
                else
                {
                    note("Open a camera to list its features.");
                }
                ImGui::EndChild();
                ImGui::PopStyleVar();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Log", nullptr, flags(Tab::log)))
            {
                tab_ = Tab::log;
                log_tab();
                ImGui::EndTabItem();
            }
            if (calibration_open_)
            {
                bool open = true;
                if (ImGui::BeginTabItem("Colour calibration", &open, flags(Tab::calibration)))
                {
                    tab_ = Tab::calibration;
                    calibration_tab();
                    ImGui::EndTabItem();
                }
                if (not open)
                {
                    request_close_calibration();
                }
            }
            ImGui::EndTabBar();
        }
        select_tab_.reset();
    }

    void App::empty_view()
    {
        ImVec2 const at = ImGui::GetCursorScreenPos();
        ImVec2 const room = ImGui::GetContentRegionAvail();
        ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + room.x, at.y + room.y), colour::VIEW);
        float const width = std::min(room.x, scaled(460.0f));
        ImGui::SetCursorScreenPos(ImVec2(at.x + (room.x - width) / 2.0f, at.y + room.y * 0.38f));
        ImGui::BeginGroup();
        ImGui::PushTextWrapPos(ImGui::GetCursorPos().x + width);
        if (opening_)
        {
            std::string const title = std::format("Opening {}", name_of(opening_launch_.found.info));
            heading(title.c_str());
            muted("Reading the camera's description and features...");
            ImGui::ProgressBar(-1.0f * static_cast<float>(ImGui::GetTime()), ImVec2(width, scaled(8.0f)), "");
        }
        else
        {
            heading("No camera open");
            muted("KickCam finds GigE Vision, USB3 Vision, UVC, RealSense, Player One and Touptek cameras.");
            ImGui::Spacing();
            if (button("Open a camera...", Look::primary))
            {
                show_picker();
            }
        }
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();
    }

    void App::live_tab()
    {
        if (not session_)
        {
            empty_view();
            return;
        }
        Picture picture{display_.texture(), 0, display_.width(), display_.height(), display_.mirror_x(), display_.mirror_y()};
        if (compare_ == Compare::split and plain_.width() == display_.width())
        {
            picture.before = plain_.texture();
        }
        if (compare_ == Compare::uncalibrated and plain_.width() == display_.width())
        {
            picture.texture = plain_.texture();
        }
        live_toolbar();
        live_.draw(picture, picking_);
        session_->set_hover(live_.hovered());
        session_->set_histogram_area(live_.visible());
        if (auto picked = live_.take_picked(64))
        {
            session_->set_reference(*picked);
            picking_ = false;
            if (session_->balance_owner() == Owner::off and session_->balance_adjustable())
            {
                session_->balance_once();
                log_.info("White balance area set: balancing once on it.");
            }
            else
            {
                log_.info("White balance area set.");
            }
        }
        live_overlays();
    }

    void App::begin_view_toolbar()
    {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, colour::PANEL2);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(scaled(10.0f), scaled(6.0f)));
        ImGui::BeginChild("view_toolbar", ImVec2(0.0f, ImGui::GetFrameHeight() + scaled(12.0f)), ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    }

    void App::end_view_toolbar()
    {
        std::string const& readout = session_->readout();
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        if (readout.empty())
        {
            align_right(ImGui::CalcTextSize("move over the image").x);
            muted("move over the image");
        }
        else
        {
            align_right(mono_width(readout.c_str()));
            mono(readout.c_str(), colour::MUTED);
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y);
    }

    void App::live_toolbar()
    {
        begin_view_toolbar();
        if (small_button("Fit", Look::ghost, nullptr, "Fit the image (right double-click or Esc)."))
        {
            live_.fit();
        }
        ImGui::SameLine();
        if (small_button("1:1", Look::ghost, nullptr, "One image pixel per screen pixel."))
        {
            live_.one_to_one();
        }
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        std::string const zoom = std::format("{:.0f}%", live_.zoom() * 100.0f);
        muted(zoom.c_str());
        ImGui::SameLine();
        char const* reason = nullptr;
        if (not session_->calibrated())
        {
            reason = "Calibrate colour first: Colour page or Camera menu.";
        }
        Compare compare = compare_shown();
        if (segmented<Compare>("compare", COMPARE, compare, reason))
        {
            compare_ = compare;
        }
        ImGui::SameLine(0.0f, scaled(16.0f));
        checkbox("Histogram", &histogram_shown_);
        end_view_toolbar();
    }

    void App::histogram(ImVec2 corner)
    {
        float const histogram_width = scaled(220.0f);
        ImGui::SetCursorScreenPos(ImVec2(corner.x - histogram_width - scaled(16.0f), corner.y));
        begin_box(Tone::idle, false);
        if (session_->histogram_of_area())
        {
            ImGui::TextUnformatted("Histogram, zoomed area");
        }
        else
        {
            ImGui::TextUnformatted("Histogram");
        }
        ImGui::SameLine();
        std::optional<processing::Layout> const layout = session_->layout();
        if (layout and *layout == processing::Layout::depth)
        {
            muted("not measured for depth");
        }
        else if (not session_->histogram_measured())
        {
            muted("waiting for frames");
        }
        else
        {
            float const clipped = session_->clipped() * 100.0f;
            if (clipped <= 0.0f)
            {
                muted("no clipping");
            }
            else
            {
                std::string text = std::format("clipped {:.1f}%", clipped);
                if (clipped < 0.01f)
                {
                    text = "clipped < 0.01%";
                }
                else if (clipped < 1.0f)
                {
                    text = std::format("clipped {:.2f}%", clipped);
                }
                ImU32 tone = colour::WARN;
                if (clipped >= CLIPPED_BAD)
                {
                    tone = colour::BAD;
                }
                ImGui::TextColored(vec(tone), "%s", text.c_str());
            }
            ImGui::SameLine();
            if (session_->histogram_decoded())
            {
                muted("decoded");
            }
            else
            {
                muted("raw");
            }
        }
        char const* colour_reason = nullptr;
        if (not session_->colour_histogram())
        {
            colour_reason = "Needs a colour image.";
        }
        segmented<HistogramView>("histogram_view", HISTOGRAM_VIEWS, histogram_view_, colour_reason);
        bool const colour = session_->colour_histogram() and histogram_view_ == HistogramView::rgb;
        auto const& bins = session_->histogram();
        auto const& channels = session_->channel_histograms();
        // The end bins hold the crushed and the clipped samples: their spikes would flatten the rest.
        auto inner_peak = [](std::array<float, processing::BINS> const& values)
        {
            return *std::max_element(values.begin() + 1, values.end() - 1);
        };
        float peak = inner_peak(bins);
        if (colour)
        {
            for (auto const& channel : channels)
            {
                peak = std::max(peak, inner_peak(channel));
            }
        }
        if (peak <= 0.0f)
        {
            peak = std::max(bins.front(), bins.back());
        }
        float const top = std::max(peak, 1e-6f);
        ImVec2 const plot_size(histogram_width, scaled(50.0f));
        ImGui::PlotHistogram("##histogram", bins.data(), static_cast<int>(bins.size()), 0, nullptr, 0.0f, top, plot_size);
        ImVec2 const padding = ImGui::GetStyle().FramePadding;
        ImVec2 const low = ImGui::GetItemRectMin();
        ImVec2 const high = ImGui::GetItemRectMax();
        ImVec2 const inner_min(low.x + padding.x, low.y + padding.y);
        ImVec2 const inner_max(high.x - padding.x, high.y - padding.y);
        float const step = (inner_max.x - inner_min.x) / static_cast<float>(processing::BINS);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(inner_min, inner_max, true);
        if (colour)
        {
            constexpr std::array<ImU32, 3> CURVES{IM_COL32(235, 72, 72, 255), IM_COL32(72, 205, 96, 255),
                                                  IM_COL32(86, 132, 255, 255)};
            for (std::size_t channel = 0; channel < 3; ++channel)
            {
                for (std::size_t bin = 0; bin + 1 < processing::BINS; ++bin)
                {
                    float const a = std::min(channels[channel][bin] / top, 1.0f);
                    float const b = std::min(channels[channel][bin + 1] / top, 1.0f);
                    draw->AddLine(ImVec2(inner_min.x + (static_cast<float>(bin) + 0.5f) * step, inner_max.y - a * (inner_max.y - inner_min.y)),
                                  ImVec2(inner_min.x + (static_cast<float>(bin) + 1.5f) * step, inner_max.y - b * (inner_max.y - inner_min.y)),
                                  CURVES[channel], 1.5f);
                }
            }
        }
        for (std::size_t bin : {std::size_t{0}, processing::BINS - 1})
        {
            if (bins[bin] > top)
            {
                float const left = inner_min.x + static_cast<float>(bin) * step;
                float const tip = scaled(5.0f);
                draw->AddTriangleFilled(ImVec2(left, inner_min.y), ImVec2(left + step, inner_min.y),
                                        ImVec2(left + step / 2.0f, inner_min.y + tip), colour::BAD);
            }
        }
        draw->PopClipRect();
        ImGui::SetItemTooltip("Raw samples, or the decoded image for JPEG and YUV: luminance as bars, red, green and blue as lines, scaled to the "
                              "highest bin between the ends. The top bin holds the clipped samples, the bottom one the crushed ones: "
                              "a red mark caps an end bin above the scale.");
        end_box();
    }

    void App::live_overlays()
    {
        ImVec2 const view_min = live_.view_min();
        ImVec2 const view_max = live_.view_max();
        ImDrawList* drawing = ImGui::GetWindowDrawList();
        uint32_t const width = display_.width();
        drawing->PushClipRect(view_min, view_max, true);
        auto box = [&](double x0, double y0, double x1, double y1, ImU32 shade, float thickness)
        {
            ImVec2 const a = live_.on_screen(x0, y0);
            ImVec2 const b = live_.on_screen(x1, y1);
            drawing->AddRect(ImVec2(std::min(a.x, b.x), std::min(a.y, b.y)), ImVec2(std::max(a.x, b.x), std::max(a.y, b.y)), shade, 0.0f, 0,
                             thickness);
            return ImVec2(std::min(a.x, b.x), std::max(a.y, b.y));
        };
        auto const& corners = session_->calibration().corners();
        if (outline_ and corners)
        {
            double const half = std::hypot((*corners)[1].x - (*corners)[0].x, (*corners)[1].y - (*corners)[0].y) / 5.0 / 4.0;
            for (processing::Point const& centre : processing::patch_centres(*corners))
            {
                box(centre.x - half, centre.y - half, centre.x + half, centre.y + half, IM_COL32(62, 224, 122, 255), scaled(1.5f));
            }
        }
        auto const& overlay = session_->balance_overlay();
        if (balance_overlay_ and overlay and not picking_ and overlay->width == width and overlay->height == display_.height())
        {
            bool const balancing = session_->balancing_once() or session_->balance_owner() == Owner::kickcam;
            ImU32 const green = IM_COL32(62, 224, 122, 255);
            // Zones as accumulate() splits the frame; a grid coarser than ZONES merges them.
            auto cell = [&](std::size_t x, std::size_t y, std::size_t grid, ImU32 fill, ImU32 edge)
            {
                double const w = static_cast<double>(overlay->width) / static_cast<double>(grid);
                double const h = static_cast<double>(overlay->height) / static_cast<double>(grid);
                ImVec2 const a = live_.on_screen(static_cast<double>(x) * w, static_cast<double>(y) * h);
                ImVec2 const b = live_.on_screen(static_cast<double>(x + 1) * w, static_cast<double>(y + 1) * h);
                ImVec2 const low(std::min(a.x, b.x), std::min(a.y, b.y));
                ImVec2 const high(std::max(a.x, b.x), std::max(a.y, b.y));
                drawing->AddRectFilled(low, high, fill);
                if (edge != 0)
                {
                    drawing->AddRect(low, high, edge, 0.0f, 0, scaled(1.0f));
                }
            };
            std::string label;
            switch (overlay->on)
            {
                case BalanceOn::grey_areas:
                {
                    std::size_t const merge = processing::ZONES / overlay->grid;
                    for (std::size_t y = 0; y < overlay->grid; ++y)
                    {
                        for (std::size_t x = 0; x < overlay->grid; ++x)
                        {
                            if (overlay->grey.test(y * merge * processing::ZONES + x * merge))
                            {
                                cell(x, y, overlay->grid, IM_COL32(62, 224, 122, 40), IM_COL32(62, 224, 122, 200));
                            }
                        }
                    }
                    label = "Grey areas";
                    if (not overlay->enough)
                    {
                        label = "Few grey areas: balancing on the whole image";
                    }
                    break;
                }
                case BalanceOn::shades_of_grey:
                case BalanceOn::grey_edge:
                {
                    for (std::size_t zone = 0; zone < overlay->weight.size(); ++zone)
                    {
                        auto const alpha = static_cast<unsigned int>(std::lround(150.0f * overlay->weight[zone]));
                        if (alpha > 0)
                        {
                            cell(zone % processing::ZONES, zone / processing::ZONES, processing::ZONES, IM_COL32(62, 224, 122, alpha), 0);
                        }
                    }
                    label = "Shades of grey: the brighter the zone, the more it weighs";
                    if (overlay->on == BalanceOn::grey_edge)
                    {
                        label = "Grey edge: the more edges in the zone, the more it weighs";
                    }
                    break;
                }
                case BalanceOn::area:
                {
                    processing::Region const& area = overlay->area;
                    box(area.x, area.y, area.x + area.width, area.y + area.height, IM_COL32(255, 255, 255, 255), scaled(2.0f));
                    label = "White balance area";
                    break;
                }
            }
            if (not balancing)
            {
                label += " (last balance)";
            }
            ImVec2 const size = ImGui::CalcTextSize(label.c_str());
            ImVec2 const at(view_min.x + scaled(12.0f), view_max.y - size.y - scaled(14.0f));
            drawing->AddRectFilled(ImVec2(at.x - scaled(6.0f), at.y - scaled(3.0f)), ImVec2(at.x + size.x + scaled(6.0f), at.y + size.y + scaled(3.0f)),
                                   IM_COL32(10, 12, 14, 205), scaled(3.0f));
            drawing->AddText(at, green, label.c_str());
        }
        char const* hint = "Wheel: zoom   Right drag: pan   Right double-click or Esc: fit";
        ImVec2 const hint_size = ImGui::CalcTextSize(hint);
        drawing->AddText(ImVec2(view_max.x - hint_size.x - scaled(12.0f), view_max.y - hint_size.y - scaled(10.0f)), colour::MUTED, hint);
        drawing->PopClipRect();

        float const margin = scaled(10.0f);
        if (histogram_shown_)
        {
            histogram(ImVec2(view_max.x - margin, view_min.y + margin));
        }

        std::string banner;
        bool start = false;
        Flow const flow = session_->flow();
        if (picking_)
        {
            banner = "Drag a box on something white or grey.";
        }
        else if (flow == Flow::lost)
        {
            banner = "The camera stopped answering. Open it again.";
        }
        else if (not session_->acquiring() and not session_->changing())
        {
            banner = "Stopped. No frame from this camera yet.";
            if (session_->last_frame())
            {
                banner = "Stopped. Showing the last frame.";
            }
            start = true;
        }
        else if (flow == Flow::waiting)
        {
            banner = "Waiting for the first frame.";
        }
        else if (flow == Flow::stalled)
        {
            banner = std::format("No frame for {:.0f} s. Showing the last one.", session_->frame_age());
        }
        else if (flow == Flow::not_shown)
        {
            banner = std::format("Frame received, not shown: {}", session_->display_error());
        }
        if (not banner.empty())
        {
            float banner_width = ImGui::CalcTextSize(banner.c_str()).x + scaled(24.0f);
            if (start or picking_)
            {
                banner_width += scaled(86.0f);
            }
            banner_width = std::min(banner_width, view_max.x - view_min.x - 2.0f * margin);
            ImGui::SetCursorScreenPos(ImVec2((view_min.x + view_max.x - banner_width) / 2.0f, view_min.y + scaled(56.0f)));
            begin_box(Tone::idle, false);
            ImGui::AlignTextToFramePadding();
            ImGui::PushTextWrapPos(ImGui::GetCursorPos().x + banner_width);
            ImGui::TextUnformatted(banner.c_str());
            ImGui::PopTextWrapPos();
            if (start)
            {
                ImGui::SameLine();
                if (small_button("Start", Look::go, start_reason()))
                {
                    start_stop();
                }
            }
            else if (picking_)
            {
                ImGui::SameLine();
                if (small_button("Cancel"))
                {
                    picking_ = false;
                }
            }
            end_box();
        }
    }

    void App::status_bar()
    {
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, colour::BAR);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(scaled(10.0f), scaled(5.0f)));
        ImGui::BeginChild("status", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        Tone tone = Tone::idle;
        std::string state = "No camera";
        if (opening_)
        {
            tone = Tone::busy;
            state = "Opening";
        }
        else if (session_)
        {
            state = std::format("Stopped  {}", session_->name());
            if (session_->applying())
            {
                tone = Tone::warn;
                state = std::format("Applying  {}", session_->name());
            }
            else if (session_->streaming())
            {
                tone = Tone::ok;
                state = std::format("Streaming  {}", session_->name());
            }
            else if (session_->changing())
            {
                tone = Tone::busy;
                state = std::format("Changing  {}", session_->name());
            }
        }
        dot(tone);
        ImGui::SameLine();
        ImGui::TextUnformatted(state.c_str());
        if (session_)
        {
            bar_separator();
            std::string format = "no frame yet";
            if (auto const& frame = session_->last_frame())
            {
                format = std::format("{}x{}", frame->width, frame->height);
                Feature const& pixel_format = session_->feature("PixelFormat");
                if (pixel_format.readable)
                {
                    format += "  " + pixel_format.entry;
                }
            }
            muted(format.c_str());
            bar_separator();
            std::string const fps = std::format("{:.1f} fps", session_->fps());
            muted(fps.c_str());
            bar_separator();
            Health const health = health_of(*session_);
            if (pill(health.text.c_str(), health.tone, true))
            {
                page_ = Page::stream;
            }
            if (session_->flow() == Flow::not_shown)
            {
                ImGui::SetItemTooltip("%s\nStream page", session_->display_error().c_str());
            }
            else
            {
                ImGui::SetItemTooltip("Stream page");
            }
            bar_separator();
            muted(display_.backend().c_str());
            bar_separator();
            if (session_->calibrated())
            {
                muted("Colour calibrated");
            }
            else
            {
                muted("Colour neutral");
            }
        }
        bar_separator();
        std::string message = "No warnings or errors";
        Tone level = Tone::idle;
        for (auto line = log_.lines().rbegin(); line != log_.lines().rend(); ++line)
        {
            if (line->level != Level::info)
            {
                message = std::format("{}  {}", clock_time(line->time), line->text);
                level = tone_of(line->level);
                break;
            }
        }
        dot(level);
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, colour::MUTED);
        if (ImGui::Selectable(message.c_str(), false, ImGuiSelectableFlags_None, ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)))
        {
            select_tab_ = Tab::log;
        }
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip("Open the log");
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    }

    void App::modals()
    {
        switch (modal_)
        {
            case Modal::none:     { break; }
            case Modal::picker:   { picker_modal(); break; }
            case Modal::load:     { load_modal(); break; }
            case Modal::keys:     { keys_modal(); break; }
            case Modal::about:    { about_modal(); break; }
            case Modal::licences: { licences_modal(); break; }
            case Modal::leave:    { leave_modal(); break; }
            case Modal::path:     { path_modal(); break; }
            case Modal::unsaved:  { unsaved_modal(); break; }
        }
    }

    void App::picker_modal()
    {
        if (not begin_modal("Open a camera", scaled(880.0f)))
        {
            return;
        }
        bool cancel = escaped();
        std::string open_spec;
        if (session_)
        {
            open_spec = session_->launch().found.spec;
        }
        auto choice = picker_.draw(open_spec, cancel);
        if (choice or cancel)
        {
            ImGui::CloseCurrentPopup();
            modal_ = Modal::none;
        }
        ImGui::EndPopup();
        if (choice)
        {
            leaving_to_ = Launch{choice->found, options_, choice->start};
            if (failed_reopen_ and failed_reopen_->found.spec == choice->found.spec)
            {
                leaving_to_ = *failed_reopen_;
                leaving_to_->start = choice->start;
            }
            leave(Leaving::open);
        }
    }

    void App::leave(Leaving leaving)
    {
        leaving_ = leaving;
        if (session_ and session_->dirty())
        {
            modal_ = Modal::unsaved;
            return;
        }
        proceed();
    }

    void App::proceed()
    {
        switch (leaving_)
        {
            case Leaving::open:
            {
                if (leaving_to_)
                {
                    Launch launch = std::move(*leaving_to_);
                    leaving_to_.reset();
                    open(std::move(launch));
                }
                break;
            }
            case Leaving::close:
            {
                end_session();
                break;
            }
            case Leaving::quit:
            {
                quit_ = true;
                break;
            }
        }
    }

    void App::end_session()
    {
        close_calibration(false);
        picking_ = false;
        session_.reset();
        pending_load_.reset();
        if (modal_ == Modal::load or modal_ == Modal::path or modal_ == Modal::leave)
        {
            modal_ = Modal::none;
        }
    }

    void App::unsaved_modal()
    {
        if (not begin_modal("Unsaved changes", scaled(560.0f)))
        {
            return;
        }
        bool const escape = escaped();
        if (session_)
        {
            std::string const text = std::format("{}: the camera or the colour calibration changed since the last save or load. Save "
                                                 "writes {}.", session_->name(), basename(session_->file()));
            note(text.c_str());
        }
        ImGui::Separator();
        bool const cancel = button("Cancel") or escape;
        ImGui::SameLine();
        bool const discard = button("Discard changes");
        ImGui::SameLine();
        bool const keep = button("Save settings", Look::primary);
        if (cancel or discard or keep or not session_)
        {
            ImGui::CloseCurrentPopup();
            modal_ = Modal::none;
        }
        ImGui::EndPopup();
        if (keep)
        {
            save();
        }
        if (cancel or (keep and session_ and session_->dirty()))
        {
            leaving_to_.reset();
            return;
        }
        if (discard or keep or not session_)
        {
            proceed();
        }
    }

    void App::load_modal()
    {
        if (not begin_modal("Load parameters", scaled(760.0f)))
        {
            return;
        }
        bool const escape = escaped();
        bool close = false;
        bool another = false;
        bool confirmed = false;
        if (not pending_load_ or not session_)
        {
            close = true;
        }
        else if (not *pending_load_)
        {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(vec(colour::BAD), "%s", pending_load_->error().message().c_str());
            ImGui::PopTextWrapPos();
            ImGui::Separator();
            another = button("Choose another file...", Look::ghost);
            ImGui::SameLine();
            align_right(ImGui::CalcTextSize("Close").x + scaled(20.0f));
            close = button("Close");
        }
        else
        {
            PendingLoad const& pending = **pending_load_;
            std::string summary = std::format("{}: {} parameters. {} differ from the camera now:", pending.path, pending.settings.size(),
                                              pending.differences.size());
            if (pending.differences.empty())
            {
                summary = std::format("{}: {} parameters. None differs from the camera now.", pending.path, pending.settings.size());
            }
            ImGui::TextWrapped("%s", summary.c_str());
            if (not pending.differences.empty()
                and ImGui::BeginTable("differences", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH,
                                      ImVec2(0.0f, std::min(scaled(300.0f), ImGui::GetTextLineHeightWithSpacing()
                                                            * static_cast<float>(pending.differences.size() + 2)))))
            {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn("Feature");
                ImGui::TableSetupColumn("Camera now");
                ImGui::TableSetupColumn("In the file");
                ImGui::TableHeadersRow();
                for (Difference const& difference : pending.differences)
                {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextUnformatted(difference.feature.c_str());
                    ImGui::TableSetColumnIndex(1);
                    muted(difference.now.c_str());
                    ImGui::TableSetColumnIndex(2);
                    ImGui::TextUnformatted(difference.file.c_str());
                }
                ImGui::EndTable();
            }
            if (session_->locked())
            {
                ImGui::Spacing();
                begin_box(Tone::warn);
                ImGui::TextUnformatted("The camera is streaming. Load stops it, loads, then starts it again: frames pause until it restarts.");
                end_box();
            }
            if (session_->dirty())
            {
                note("Unsaved changes in the camera will be replaced.");
            }
            ImGui::Separator();
            another = button("Choose another file...", Look::ghost);
            ImGui::SameLine();
            char const* label = "Load";
            if (session_->locked())
            {
                label = "Stop, load and restart";
            }
            align_right(ImGui::CalcTextSize("Cancel").x + ImGui::CalcTextSize(label).x + scaled(48.0f));
            close = button("Cancel");
            ImGui::SameLine();
            confirmed = button(label, Look::primary);
        }
        close = close or escape;
        if (close or another or confirmed)
        {
            ImGui::CloseCurrentPopup();
            modal_ = Modal::none;
        }
        ImGui::EndPopup();
        if (confirmed)
        {
            PendingLoad pending = std::move(**pending_load_);
            remember_recent(pending.path);
            session_->load(std::move(pending));
            features_.invalidate();
        }
        if (another)
        {
            choose_file(Purpose::load);
        }
        if (close or another or confirmed)
        {
            pending_load_.reset();
        }
    }

    void App::log_tab()
    {
        static constexpr std::array<Choice<LogFilter>, 3> FILTERS{{
            {LogFilter::all, "All"},
            {LogFilter::problems, "Warnings and errors"},
            {LogFilter::errors, "Errors"},
        }};
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(scaled(12.0f), scaled(10.0f)));
        ImGui::BeginChild("log", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding);
        ImGui::SetNextItemWidth(scaled(200.0f));
        combo<LogFilter>("##log_filter", FILTERS, log_filter_);

        std::vector<Log::Line const*> shown;
        for (Log::Line const& line : log_.lines())
        {
            bool keep = true;
            if (log_filter_ == LogFilter::problems)
            {
                keep = line.level != Level::info;
            }
            else if (log_filter_ == LogFilter::errors)
            {
                keep = line.level == Level::error;
            }
            if (keep)
            {
                shown.push_back(&line);
            }
        }
        auto text_of = [](Log::Line const& line)
        {
            std::string text = std::format("{}  {:<7}  {}", clock_time(line.time), level_name(line.level), line.text);
            if (line.repeats > 0)
            {
                text += std::format(" (x{})", line.repeats + 1);
            }
            return text;
        };

        ImGui::SameLine();
        char const* copy_reason = nullptr;
        if (shown.empty())
        {
            copy_reason = "Nothing to copy.";
        }
        if (button("Copy", Look::plain, copy_reason))
        {
            std::string all;
            for (Log::Line const* line : shown)
            {
                all += text_of(*line);
                all += '\n';
            }
            ImGui::SetClipboardText(all.c_str());
        }
        ImGui::SameLine();
        char const* clear_reason = nullptr;
        if (log_.lines().empty())
        {
            clear_reason = "Nothing to clear.";
        }
        if (button("Clear", Look::plain, clear_reason))
        {
            log_.clear();
        }
        ImGui::Spacing();

        if (ImGui::BeginChild("log_lines", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders))
        {
            bool const follow = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f;
            if (shown.empty())
            {
                muted("No messages.");
            }
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(shown.size()));
            while (clipper.Step())
            {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
                {
                    Log::Line const& line = *shown[static_cast<std::size_t>(i)];
                    std::string const text = text_of(line);
                    ImU32 ink = colour::INK;
                    if (line.level != Level::info)
                    {
                        ink = tone_colour(tone_of(line.level));
                    }
                    mono(text.c_str(), ink);
                }
            }
            if (follow)
            {
                ImGui::SetScrollHereY(1.0f);
            }
        }
        ImGui::EndChild();
        ImGui::EndChild();
        ImGui::PopStyleVar();
    }

    void App::keys_modal()
    {
        if (not begin_modal("Mouse and keys", scaled(520.0f)))
        {
            return;
        }
        bool const escape = escaped();
        constexpr std::array<std::array<char const*, 2>, 13> KEYS{{
            {"Wheel", "zoom around the cursor"},
            {"Right drag", "pan"},
            {"Right double-click", "fit the image"},
            {"Esc", "fit the image, or close a dialog"},
            {"Left drag on the split line", "move the before and after split"},
            {"Space", "start or stop"},
            {"Ctrl+O", "open a camera"},
            {"Ctrl+S", "save parameters"},
            {"Ctrl+Shift+S", "save parameters as"},
            {"Ctrl+L", "load parameters"},
            {"F12", "snapshot to the last folder"},
            {"Shift+F12", "snapshot to another folder"},
            {"F1, F2, F3", "live view, features, colour calibration"},
        }};
        if (ImGui::BeginTable("keys", 2, ImGuiTableFlags_SizingFixedFit))
        {
            for (auto const& [key, action] : KEYS)
            {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                muted(key);
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(action);
            }
            ImGui::EndTable();
        }
        ImGui::Separator();
        if (button("Close", Look::primary) or escape)
        {
            ImGui::CloseCurrentPopup();
            modal_ = Modal::none;
        }
        ImGui::EndPopup();
    }

    void App::about_modal()
    {
        if (not begin_modal("About KickCam UI", scaled(480.0f)))
        {
            return;
        }
        bool const escape = escaped();
        heading("KickCam UI");
        std::string const version = std::format("Version {}", KICKCAM_GIT_DESCRIBE);
        muted(version.c_str());
        note("Configure and stream GenICam, UVC, RealSense, Player One and Touptek cameras, and calibrate their colours. "
             "Licence CeCILL-C; see Help > Licences for the text and the components used.");
        ImGui::Separator();
        if (button("Close", Look::primary) or escape)
        {
            ImGui::CloseCurrentPopup();
            modal_ = Modal::none;
        }
        ImGui::EndPopup();
    }

    void App::licences_modal()
    {
        if (not begin_modal("Licences", scaled(960.0f)))
        {
            return;
        }
        bool const escape = escaped();
        std::span<Embedded const> const licences = embedded_licences();
        float const height = scaled(480.0f);
        bool changed = false;
        if (ImGui::BeginChild("components", ImVec2(scaled(190.0f), height), ImGuiChildFlags_Borders))
        {
            for (std::size_t i = 0; i < licences.size(); ++i)
            {
                std::string const name{licences[i].name};
                if (ImGui::Selectable(name.c_str(), i == licence_))
                {
                    licence_ = i;
                    changed = true;
                }
            }
        }
        ImGui::EndChild();
        ImGui::SameLine();
        if (ImGui::BeginChild("text", ImVec2(0.0f, height), ImGuiChildFlags_Borders))
        {
            if (changed)
            {
                ImGui::SetScrollY(0.0f);
            }
            std::string const text{licences[licence_].data.begin(), licences[licence_].data.end()};
            ImGui::PushTextWrapPos(0.0f);
            mono(text.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::EndChild();
        ImGui::Separator();
        if (button("Close", Look::primary) or escape)
        {
            ImGui::CloseCurrentPopup();
            modal_ = Modal::none;
        }
        ImGui::EndPopup();
    }

    void App::leave_modal()
    {
        if (not begin_modal("Leave colour calibration?", scaled(520.0f)))
        {
            return;
        }
        bool const escape = escaped();
        note("The calibration is not finished. Prepare the camera changed some camera settings.");
        ImGui::Separator();
        bool stay = button("Stay");
        ImGui::SameLine();
        bool const keep = button("Leave, keep camera settings");
        ImGui::SameLine();
        bool const restore = button("Leave and restore them", Look::primary);
        stay = stay or escape or not session_;
        if (stay or keep or restore)
        {
            ImGui::CloseCurrentPopup();
            modal_ = Modal::none;
        }
        ImGui::EndPopup();
        if (keep or restore)
        {
            close_calibration(restore);
        }
    }

    void App::path_modal()
    {
        if (not begin_modal("Path", scaled(560.0f)))
        {
            return;
        }
        bool const escape = escaped();
        note("No file dialog on this system (on Linux, install kdialog or zenity). Type the path.");
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::IsWindowAppearing())
        {
            ImGui::SetKeyboardFocusHere();
        }
        bool const entered = ImGui::InputText("##path", typed_path_.data(), typed_path_.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::Separator();
        bool const cancel = button("Cancel") or escape;
        ImGui::SameLine();
        char const* reason = nullptr;
        if (typed_path_[0] == '\0')
        {
            reason = "Type a path first.";
        }
        bool const confirmed = (button("OK", Look::primary, reason) or entered) and reason == nullptr;
        if (cancel or confirmed)
        {
            ImGui::CloseCurrentPopup();
            modal_ = Modal::none;
        }
        ImGui::EndPopup();
        if (confirmed)
        {
            chosen(dialog_purpose_, typed_path_.data());
        }
    }

    void App::choose_file(Purpose purpose)
    {
        if (not session_ or save_dialog_ or open_dialog_ or folder_dialog_)
        {
            return;
        }
        dialog_purpose_ = purpose;
        dialog_session_ = sessions_;
        std::string start = std::filesystem::absolute(session_->file()).string();
        if (purpose == Purpose::chart)
        {
            start = std::filesystem::absolute("kickcam-chart.svg").string();
        }
        else if (purpose == Purpose::snapshot)
        {
            start = std::filesystem::absolute(snapshot_folder_).string();
        }
        if (not pfd::settings::available())
        {
            std::size_t const length = std::min(start.size(), typed_path_.size() - 1);
            std::copy_n(start.data(), length, typed_path_.data());
            typed_path_[length] = '\0';
            modal_ = Modal::path;
            return;
        }
        std::vector<std::string> const parameters{"Parameter files (*.txt)", "*.txt", "All files", "*"};
        switch (purpose)
        {
            case Purpose::save_as:
            {
                save_dialog_ = std::make_unique<pfd::save_file>("Save the camera parameters", start, parameters);
                break;
            }
            case Purpose::load:
            {
                open_dialog_ = std::make_unique<pfd::open_file>("Load camera parameters", start, parameters);
                break;
            }
            case Purpose::chart:
            {
                save_dialog_ = std::make_unique<pfd::save_file>("Save the KickCam chart", start,
                                                                std::vector<std::string>{"SVG images (*.svg)", "*.svg"});
                break;
            }
            case Purpose::snapshot:
            {
                folder_dialog_ = std::make_unique<pfd::select_folder>("Snapshot folder", start);
                break;
            }
        }
    }

    // The dialogs run beside the window: poll them, the stream goes on.
    void App::dialogs()
    {
        std::string path;
        if (save_dialog_ and save_dialog_->ready(0))
        {
            path = save_dialog_->result();
            save_dialog_.reset();
        }
        if (open_dialog_ and open_dialog_->ready(0))
        {
            std::vector<std::string> const paths = open_dialog_->result();
            open_dialog_.reset();
            if (not paths.empty())
            {
                path = paths.front();
            }
        }
        if (folder_dialog_ and folder_dialog_->ready(0))
        {
            path = folder_dialog_->result();
            folder_dialog_.reset();
        }
        if (path.empty())
        {
            return;
        }
        bool const any_camera = dialog_purpose_ == Purpose::chart or dialog_purpose_ == Purpose::snapshot;
        if (not any_camera and (not session_ or dialog_session_ != sessions_))
        {
            log_.warning(std::format("{} not used: the camera changed while choosing it.", path));
            return;
        }
        chosen(dialog_purpose_, path);
    }

    void App::chosen(Purpose purpose, std::string const& path)
    {
        if (not session_)
        {
            return;
        }
        switch (purpose)
        {
            case Purpose::save_as:
            {
                session_->set_file(path);
                save();
                break;
            }
            case Purpose::load:
            {
                prepare_load(path);
                break;
            }
            case Purpose::chart:
            {
                std::ofstream out(path);
                out << chart_svg();
                out.close();
                if (out)
                {
                    log_.info(std::format("Saved the chart to {}. Print it at 100%.", path));
                }
                else
                {
                    log_.error(std::format("{}: cannot write", path));
                }
                break;
            }
            case Purpose::snapshot:
            {
                snapshot_folder_ = path;
                if (snapshot_reason() == nullptr)
                {
                    session_->snapshot(snapshot_folder_);
                }
                break;
            }
        }
    }

    void App::save()
    {
        if (not session_)
        {
            return;
        }
        if (session_->save())
        {
            remember_recent(session_->file());
            features_.invalidate();
            if (calibration_open_ and wizard_.step() == Step::save)
            {
                wizard_saved_ = true;
                wizard_saved_at_ = std::chrono::system_clock::now();
            }
        }
    }

    void App::snapshot()
    {
        if (snapshot_folder_.empty())
        {
            choose_file(Purpose::snapshot);
            return;
        }
        session_->snapshot(snapshot_folder_);
    }

    char const* App::snapshot_reason() const
    {
        if (char const* reason = no_camera())
        {
            return reason;
        }
        if (not session_->streaming())
        {
            return "Start the stream: a snapshot takes the next frame shown.";
        }
        if (session_->snapshot_pending())
        {
            return "Taking a snapshot.";
        }
        return nullptr;
    }

    void App::load()
    {
        if (not session_)
        {
            return;
        }
        if (std::filesystem::exists(session_->file()))
        {
            prepare_load(session_->file());
            return;
        }
        choose_file(Purpose::load);
    }

    void App::prepare_load(std::string const& path)
    {
        if (not session_)
        {
            return;
        }
        pending_load_ = session_->prepare_load(path);
        modal_ = Modal::load;
    }

    void App::remember_recent(std::string const& path)
    {
        std::erase(recent_, path);
        recent_.insert(recent_.begin(), path);
        if (recent_.size() > RECENT)
        {
            recent_.pop_back();
        }
    }
}
