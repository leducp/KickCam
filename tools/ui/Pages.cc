#include <algorithm>
#include <array>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <format>
#include <string>
#include <tuple>

#include "imgui.h"

#include "kickcam/processing/Settings.h"

#include "App.h"
#include "Labels.h"
#include "Pixels.h"
#include "Results.h"
#include "Theme.h"

namespace kickcam::ui
{
    namespace
    {
        char const* placement(bool pinned)
        {
            if (pinned)
            {
                return "in place";
            }
            return "copied";
        }

        struct Resolution
        {
            int64_t width;
            int64_t height;
        };

        constexpr std::array<Resolution, 8> RESOLUTIONS{{
            {1920, 1080}, {1280, 1024}, {1280, 960}, {1280, 720}, {1024, 768}, {800, 600}, {640, 480}, {320, 240},
        }};

        constexpr char const* RESTARTS = "Streaming locks it: a change stops the stream, applies, then starts it again.";

        constexpr std::array<Choice<processing::Interpolation>, 5> INTERPOLATIONS{{
            {processing::Interpolation::malvar, "Malvar-He-Cutler"},
            {processing::Interpolation::gbtf, "GBTF"},
            {processing::Interpolation::mlri, "MLRI"},
            {processing::Interpolation::directional, "directional (4:2:2)"},
            {processing::Interpolation::malvar_quad, "Malvar per quad (4:2:2)"},
        }};

        constexpr char const* UNUSED_BY_422 = "No effect with a 4:2:2 demosaic: it converts through the sRGB curve at gamma 1.";
        constexpr char const* QUAD_NO_FILTER = "Malvar per quad takes no false colour filter.";
        constexpr char const* DIRECTIONAL_MEDIAN_ONLY = "Directional takes the median only.";

        constexpr std::array<Choice<processing::FalseColour>, 3> FALSE_COLOURS{{
            {processing::FalseColour::none, "none"},
            {processing::FalseColour::median, "median"},
            {processing::FalseColour::guided, "guided"},
        }};

        constexpr std::array<Choice<processing::Backend>, 3> BACKENDS{{
            {processing::Backend::automatic, "Auto", "Vulkan when a device takes the frame, else the CPU."},
            {processing::Backend::cpu, "CPU"},
            {processing::Backend::vulkan, "Vulkan", "A Vulkan device only: an error rather than the CPU when it cannot."},
        }};

        constexpr std::array<Choice<processing::GuidedWindow>, 2> WINDOWS{{
            {processing::GuidedWindow::five, "5 x 5"},
            {processing::GuidedWindow::three, "3 x 3"},
        }};

        constexpr std::array<Choice<BalanceOn>, 4> BALANCE_ON{{
            {BalanceOn::grey_areas, "Grey areas", "The whole image, keeping the areas that already look nearly grey."},
            {BalanceOn::shades_of_grey, "Shades of grey", "The whole image, bright surfaces weighing most: between the average and the brightest."},
            {BalanceOn::grey_edge, "Grey edge", "The edges of the whole image: large areas of one colour weigh little."},
            {BalanceOn::area, "An area", "An area you pick on something white or grey: a card, a wall."},
        }};

        constexpr std::array<char const*, 3> COLOUR_NAMES{"Red gain", "Green gain", "Blue gain"};
        constexpr std::array<char const*, 3> RATIO_NAMES{"BalanceRatio[Red]", "BalanceRatio[Green]", "BalanceRatio[Blue]"};

        // The automatic feature's Continuous entry, or why it cannot be chosen.
        char const* continuous_reason(Feature const& automatic, char const* missing, char const* read_only)
        {
            if (automatic.node == nullptr or not automatic.readable)
            {
                return missing;
            }
            if (not automatic.writable)
            {
                return read_only;
            }
            if (std::ranges::find(automatic.entries, "Continuous") == automatic.entries.end())
            {
                return missing;
            }
            return nullptr;
        }

        void no_camera_note(char const* text)
        {
            ImGui::Spacing();
            note(text);
        }
    }

    void App::control(Feature& feature, char const* reason, bool milliseconds)
    {
        if (feature.node == nullptr)
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("not on this camera");
            return;
        }
        if (not feature.readable)
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("not available now");
            return;
        }
        bool const restarts = session_->needs_restart(feature);
        if (reason == nullptr and not feature.writable and not restarts)
        {
            reason = "Read-only now: the camera does not let it change.";
        }
        ImGui::PushID(feature.node);
        begin_greyed(reason);
        bool changed_others = false;
        if (auto const* real = dynamic_cast<genapi::Float const*>(feature.node))
        {
            ImGuiSliderFlags flags = ImGuiSliderFlags_None;
            if (feature.real_min > 0.0 and feature.real_max > 100.0 * feature.real_min)
            {
                flags = ImGuiSliderFlags_Logarithmic;
            }
            // SFNC gives ExposureTime in microseconds.
            double scale = 1.0;
            std::string unit = real->unit();
            if (milliseconds)
            {
                scale = 1000.0;
                unit = "ms";
            }
            double value = feature.real / scale;
            double min = feature.real_min / scale;
            double max = feature.real_max / scale;
            bool edited = false;
            if (restarts)
            {
                edited = ImGui::InputScalar("##value", ImGuiDataType_Double, &value, nullptr, nullptr, "%.2f",
                                            ImGuiInputTextFlags_EnterReturnsTrue);
            }
            else
            {
                edited = slider("##value", value, min, max, 2, unit, flags);
                changed_others = ImGui::IsItemDeactivatedAfterEdit();
            }
            if (edited)
            {
                session_->write(feature, value * scale);
            }
        }
        else if (auto const* integer = dynamic_cast<genapi::Integer const*>(feature.node))
        {
            int64_t value = feature.integer;
            bool edited = false;
            if (feature.shapes_payload or restarts)
            {
                edited = ImGui::InputScalar("##value", ImGuiDataType_S64, &value, &feature.integer_inc, nullptr, nullptr,
                                            ImGuiInputTextFlags_EnterReturnsTrue);
                changed_others = edited;
            }
            else
            {
                edited = slider("##value", value, feature.integer_min, feature.integer_max, integer->unit());
                changed_others = ImGui::IsItemDeactivatedAfterEdit();
            }
            if (edited)
            {
                session_->write(feature, value);
            }
        }
        else if (dynamic_cast<genapi::Boolean*>(feature.node) != nullptr)
        {
            bool value = feature.boolean;
            if (checkbox("##value", &value))
            {
                session_->write(feature, value);
            }
        }
        else if (dynamic_cast<genapi::Enumeration*>(feature.node) != nullptr)
        {
            if (ImGui::BeginCombo("##value", spaced(feature.entry).c_str()))
            {
                for (std::string const& entry : feature.entries)
                {
                    if (ImGui::Selectable(spaced(entry).c_str(), entry == feature.entry))
                    {
                        session_->write(feature, entry);
                    }
                }
                ImGui::EndCombo();
            }
        }
        end_greyed(reason);
        if (restarts and reason == nullptr)
        {
            ImGui::SetItemTooltip("%s", RESTARTS);
        }
        ImGui::PopID();
        if (changed_others)
        {
            session_->refresh_all();
        }
    }

    void App::feature_row(char const* label, char const* name, char const* reason, bool milliseconds)
    {
        Feature& feature = session_->feature(name);
        bool const off = reason != nullptr or feature.node == nullptr or (not feature.writable and not session_->needs_restart(feature));
        row(label, off);
        control(feature, reason, milliseconds);
        end_row(name);
    }

    void App::resolution_control(char const* reason)
    {
        Feature const& width = session_->feature("Width");
        Feature const& height = session_->feature("Height");
        if (not width.readable or not height.readable)
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("not available now");
            return;
        }
        Resolution sensor{width.integer_max, height.integer_max};
        Feature const& width_max = session_->feature("WidthMax");
        Feature const& height_max = session_->feature("HeightMax");
        if (width_max.readable and height_max.readable)
        {
            sensor = {width_max.integer, height_max.integer};
        }
        bool const restarts = session_->locked();
        if (reason == nullptr and not restarts and (not width.writable or not height.writable))
        {
            reason = "Read-only now: the camera does not let it change.";
        }
        begin_greyed(reason);
        std::string const current = std::format("{} x {}", width.integer, height.integer);
        std::optional<Resolution> chosen;
        if (ImGui::BeginCombo("##resolution", current.c_str()))
        {
            if (ImGui::Selectable(std::format("{} x {} (full)", sensor.width, sensor.height).c_str(),
                                  width.integer == sensor.width and height.integer == sensor.height))
            {
                chosen = sensor;
            }
            for (Resolution const& resolution : RESOLUTIONS)
            {
                bool const fits = resolution.width <= sensor.width and resolution.height <= sensor.height;
                bool const full = resolution.width == sensor.width and resolution.height == sensor.height;
                if (not fits or full)
                {
                    continue;
                }
                if (ImGui::Selectable(std::format("{} x {}", resolution.width, resolution.height).c_str(),
                                      width.integer == resolution.width and height.integer == resolution.height))
                {
                    chosen = resolution;
                }
            }
            ImGui::EndCombo();
        }
        end_greyed(reason);
        if (restarts and reason == nullptr)
        {
            ImGui::SetItemTooltip("%s", RESTARTS);
        }
        if (chosen)
        {
            session_->set_resolution(chosen->width, chosen->height);
        }
    }

    void App::capture_page()
    {
        page_header("Capture", "What the camera does. Changes are written to the camera.");
        if (not session_)
        {
            no_camera_note("Open a camera to set its exposure, white balance and image format.");
            if (button("Open a camera...", Look::primary))
            {
                show_picker();
            }
            return;
        }
        Session& session = *session_;
        std::optional<processing::Layout> const layout = session.layout();

        Owner exposure = session.exposure_owner();
        char const* exposure_mode = "manual";
        if (exposure == Owner::camera)
        {
            exposure_mode = "camera auto";
        }
        else if (exposure == Owner::kickcam)
        {
            exposure_mode = "KickCam auto";
        }
        section("Exposure", exposure_mode);
        char const* camera_exposure = continuous_reason(session.feature("ExposureAuto"), "This camera has no ExposureAuto Continuous.",
                                                        "ExposureAuto is read-only now.");
        char const* kickcam_exposure = nullptr;
        Feature const& exposure_time = session.feature("ExposureTime");
        if (exposure_time.node == nullptr)
        {
            kickcam_exposure = "This camera has no ExposureTime.";
        }
        else if (not exposure_time.writable and exposure != Owner::camera)
        {
            kickcam_exposure = "ExposureTime is read-only now.";
        }
        else if (layout and (*layout == processing::Layout::depth or *layout == processing::Layout::jpeg))
        {
            kickcam_exposure = "Depth and JPEG frames give KickCam no measurement.";
        }
        std::array<Choice<Owner>, 3> const exposure_choices{{
            {Owner::off, "Off", "Set exposure time and gain by hand."},
            {Owner::camera, "Camera", "The camera's own algorithm (ExposureAuto).", camera_exposure},
            {Owner::kickcam, "KickCam", "KickCam measures the image and writes ExposureTime, then Gain.", kickcam_exposure},
        }};
        row("Auto");
        if (segmented<Owner>("exposure", exposure_choices, exposure))
        {
            session.set_exposure_owner(exposure);
        }
        end_row("ExposureAuto");
        if (exposure == Owner::camera)
        {
            note("The camera exposes for the whole scene. To expose for a chart or a part of the image, use KickCam auto.");
        }
        else if (exposure == Owner::kickcam)
        {
            note("KickCam adjusts ExposureTime, then Gain once the time is at its maximum.");
        }
        char const* time_reason = nullptr;
        if (exposure == Owner::camera)
        {
            time_reason = "The camera sets it: ExposureAuto is on. Choose Off to set it by hand.";
        }
        else if (exposure == Owner::kickcam)
        {
            time_reason = "KickCam auto sets it. Choose Off to set it by hand.";
        }
        feature_row("Exposure time", "ExposureTime", time_reason, true);
        char const* gain_reason = nullptr;
        Feature const& gain_auto = session.feature("GainAuto");
        if (gain_auto.readable and gain_auto.entry != "Off")
        {
            gain_reason = "GainAuto is on. Turn it off to set the gain.";
        }
        else if (exposure == Owner::kickcam)
        {
            gain_reason = "KickCam auto raises the gain once the time is at its maximum.";
        }
        feature_row("Gain", "Gain", gain_reason);
        Feature& enable = session.feature("AcquisitionFrameRateEnable");
        Feature& rate = session.feature("AcquisitionFrameRate");
        char const* rate_reason = nullptr;
        if (enable.readable and not enable.boolean)
        {
            rate_reason = "The camera runs as fast as it can: tick the box to set a rate.";
        }
        row("Frame rate", rate.node == nullptr or not rate.writable or rate_reason != nullptr);
        if (enable.node != nullptr)
        {
            control(enable, nullptr);
            ImGui::SetItemTooltip("AcquisitionFrameRateEnable");
            ImGui::SameLine();
        }
        ImGui::SetNextItemWidth(-FLT_MIN);
        control(rate, rate_reason);
        end_row("AcquisitionFrameRate");
        if (advanced("exposure_advanced"))
        {
            feature_row("Gain auto", "GainAuto", nullptr);
            feature_row("Camera gamma", "Gamma", nullptr);
            note("Colour calibration needs camera gamma 1.0; the wizard sets it.");
        }

        ImGui::Separator();
        Owner balance = session.balance_owner();
        char const* balance_mode = "manual";
        if (balance == Owner::camera)
        {
            balance_mode = "camera auto";
        }
        else if (balance == Owner::kickcam)
        {
            balance_mode = "KickCam continuous";
        }
        section("White balance", balance_mode);
        char const* camera_balance = continuous_reason(session.feature("BalanceWhiteAuto"),
                                                       "This camera has no BalanceWhiteAuto Continuous.", "BalanceWhiteAuto is read-only now.");
        char const* kickcam_balance = nullptr;
        if (not session.balance_adjustable())
        {
            kickcam_balance = "The camera has no writable red and blue gains: use its BalanceWhiteAuto.";
        }
        else if (layout and *layout != processing::Layout::bayer)
        {
            kickcam_balance = "KickCam white balance measures Bayer frames.";
        }
        std::array<Choice<Owner>, 3> const balance_choices{{
            {Owner::off, "Manual", "Set the gains by hand, or balance once."},
            {Owner::camera, "Camera", "The camera's own algorithm (BalanceWhiteAuto).", camera_balance},
            {Owner::kickcam, "KickCam",
             "KickCam keeps measuring what Balance on says and writes the red and blue gains.", kickcam_balance},
        }};
        row("Auto");
        if (segmented<Owner>("balance", balance_choices, balance))
        {
            session.set_balance_owner(balance);
        }
        end_row("BalanceWhiteAuto");

        char const* once_reason = nullptr;
        if (balance == Owner::camera)
        {
            once_reason = "Choose Manual first: the camera balances on its own.";
        }
        else if (balance == Owner::kickcam)
        {
            once_reason = "KickCam continuous already balances.";
        }
        else if (kickcam_balance != nullptr)
        {
            once_reason = kickcam_balance;
        }
        else if (session.balance_on() == BalanceOn::area and not session.reference())
        {
            once_reason = "Pick an area first, under Advanced.";
        }
        else if (not session.streaming())
        {
            once_reason = "Start the stream: KickCam measures the image.";
        }
        else if (session.balancing_once())
        {
            once_reason = "KickCam is balancing.";
        }
        row("");
        if (button("Balance once", Look::plain, once_reason,
                   "Restores the gains read at open, then writes the red and blue gains until the grey areas, or the area, read grey."))
        {
            session.balance_once();
        }
        end_row();
        Balanced const outcome = session.balanced_once();
        if (balance == Owner::off and outcome != Balanced::none)
        {
            ImGui::PushTextWrapPos(0.0f);
            ImU32 shade = colour::MUTED;
            if (outcome != Balanced::running and outcome != Balanced::settled)
            {
                shade = colour::WARN;
            }
            ImGui::TextColored(vec(shade), "%s", explain(outcome));
            ImGui::PopTextWrapPos();
        }
        char const* gains_reason = nullptr;
        if (balance == Owner::camera)
        {
            gains_reason = "The camera sets the gains: BalanceWhiteAuto is on. Choose Manual to set them.";
        }
        else if (balance == Owner::kickcam)
        {
            gains_reason = "KickCam continuous sets the gains. Choose Manual to set them.";
        }
        else if (session.balancing_once())
        {
            gains_reason = "KickCam is balancing once.";
        }
        for (Colour colour : COLOURS)
        {
            std::size_t const index = channel(colour);
            result<Reading> const& cached = session.balance()[index];
            char const* reason = gains_reason;
            if (cached and not cached->writable and reason == nullptr)
            {
                reason = "Read-only now: the camera does not let it change.";
            }
            row(COLOUR_NAMES[index], not cached or reason != nullptr);
            if (not cached)
            {
                ImGui::TextDisabled("not on this camera");
            }
            else
            {
                Reading gain = *cached;
                ImGui::PushID(static_cast<int>(index));
                begin_greyed(reason);
                if (slider("##gain", gain.value, gain.min, gain.max, 3))
                {
                    session.write_balance(colour, gain.value);
                }
                end_greyed(reason);
                ImGui::PopID();
            }
            end_row(RATIO_NAMES[index]);
        }
        balance_measure(kickcam_balance);

        ImGui::Separator();
        std::string format = "not available";
        Feature const& pixel_format = session.feature("PixelFormat");
        Feature const& width = session.feature("Width");
        Feature const& height = session.feature("Height");
        if (pixel_format.readable and width.readable and height.readable)
        {
            format = std::format("{}, {} x {}", pixel_format.entry, width.integer, height.integer);
        }
        section("Image format", format.c_str());
        if (session.locked())
        {
            note("Changing the format stops the stream, applies, then starts it again.");
        }
        feature_row("Pixel format", "PixelFormat", nullptr);
        Feature& frame_size = session.feature("FrameSize");
        if (frame_size.node != nullptr)
        {
            feature_row("Resolution", "FrameSize", nullptr);
        }
        else
        {
            row("Resolution", false);
            resolution_control(nullptr);
            end_row("Width, Height, OffsetX, OffsetY");
        }
        if (advanced("format_advanced"))
        {
            feature_row("Binning", "BinningHorizontal", nullptr);
            feature_row("Binning vertical", "BinningVertical", nullptr);
            feature_row("Binning mode", "BinningHorizontalMode", nullptr);
            feature_row("Vertical mode", "BinningVerticalMode", nullptr);
            Feature& reverse_x = session.feature("ReverseX");
            Feature& reverse_y = session.feature("ReverseY");
            row("Flip", reverse_x.node == nullptr and reverse_y.node == nullptr);
            for (Feature* reverse : {&reverse_x, &reverse_y})
            {
                char const* label = "Left-right";
                char const* tip = "ReverseX: the camera flips its readout.";
                if (reverse == &reverse_y)
                {
                    label = "Top-bottom";
                    tip = "ReverseY: the camera flips its readout.";
                    half_row();
                }
                char const* reason = nullptr;
                if (reverse->node == nullptr)
                {
                    reason = "Not on this camera: mirror the display instead.";
                }
                else if (not reverse->writable and not session.needs_restart(*reverse))
                {
                    reason = "Read-only now: the camera does not let it change.";
                }
                bool value = reverse->boolean;
                begin_greyed(reason);
                if (checkbox(label, &value))
                {
                    session.write(*reverse, value);
                }
                end_greyed(reason);
                if (reason == nullptr)
                {
                    ImGui::SetItemTooltip("%s", tip);
                }
            }
            end_row("ReverseX, ReverseY");
        }
    }

    void App::balance_measure(char const* refusal)
    {
        Session& session = *session_;
        Owner const balance = session.balance_owner();
        char const* strategy_reason = refusal;
        if (strategy_reason == nullptr and balance == Owner::camera)
        {
            strategy_reason = "The camera balances with its own algorithm.";
        }
        BalanceOn on = session.balance_on();
        std::string title = std::ranges::find(BALANCE_ON, on, &Choice<BalanceOn>::value)->label;
        title[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(title[0])));
        // After ###, the identity: the section stays open when its title changes.
        title = std::format("Advanced: balance on {}###measure", title);
        if (not advanced("balance_advanced", title.c_str()))
        {
            return;
        }
        row("Balance on", strategy_reason != nullptr);
        if (combo<BalanceOn>("##balance_on", BALANCE_ON, on, strategy_reason))
        {
            session.set_balance_on(on);
            if (on == BalanceOn::area and not session.reference() and session.streaming())
            {
                picking_ = true;
                select_tab_ = Tab::live;
            }
        }
        end_row();

        row("Overlay", refusal != nullptr);
        begin_greyed(refusal);
        checkbox("Show what the balance measures", &balance_overlay_);
        end_greyed(refusal);
        if (refusal == nullptr)
        {
            ImGui::SetItemTooltip("On the live view, after each KickCam balance step: kept once balancing stops.");
        }
        end_row();

        char const* grey_reason = strategy_reason;
        if (grey_reason == nullptr and on != BalanceOn::grey_areas)
        {
            grey_reason = "Balance on: choose Grey areas.";
        }
        std::size_t grid = session.grey_grid();
        std::array<Choice<std::size_t>, 3> const grids{{
            {4, "Large", "4 x 4 areas: a grey area must be large and even."},
            {8, "Medium", "8 x 8 areas."},
            {16, "Small", "16 x 16 areas: small grey objects count."},
        }};
        row("Grey areas", grey_reason != nullptr);
        if (segmented<std::size_t>("grey_grid", grids, grid, grey_reason))
        {
            session.set_grey_grid(grid);
        }
        end_row();

        char const* area_reason = strategy_reason;
        if (area_reason == nullptr and on != BalanceOn::area)
        {
            area_reason = "Balance on: choose An area.";
        }
        row("Area", area_reason != nullptr);
        if (picking_)
        {
            ImGui::TextColored(vec(colour::ACCENT), "Drag a box on the image");
            ImGui::SameLine();
            if (small_button("Cancel"))
            {
                picking_ = false;
            }
        }
        else
        {
            std::string area = "none picked";
            if (auto const& region = session.reference())
            {
                area = std::format("{} x {} px at {}, {}", region->width, region->height, region->x, region->y);
            }
            begin_greyed(area_reason);
            muted(area.c_str());
            end_greyed(area_reason);
            ImGui::SameLine();
            char const* pick_reason = area_reason;
            if (pick_reason == nullptr and not session.streaming())
            {
                pick_reason = "Start the stream to pick an area.";
            }
            char const* pick_tip = "Drag a box on something white or grey, or click it.";
            if (balance == Owner::off)
            {
                pick_tip = "Drag a box on something white or grey, or click it: KickCam then balances once on it.";
            }
            if (small_button("Pick", Look::plain, pick_reason, pick_tip))
            {
                picking_ = true;
                select_tab_ = Tab::live;
            }
        }
        end_row();
    }

    void App::colour_page()
    {
        page_header("Colour", "KickCam corrects the camera's colours from a calibration chart.");
        if (not session_)
        {
            no_camera_note("Open a camera to calibrate its colours.");
            return;
        }
        Session& session = *session_;
        char const* calibrate = calibrate_reason();
        auto const& fitted = session.calibration().fitted();
        ImGui::Spacing();
        begin_box(Tone::idle);
        if (session.calibrated() and session.colour_from_fit() and fitted)
        {
            std::string const when = std::format("Calibrated today {}", clock_time(session.fitted_at()).substr(0, 5));
            ImGui::TextUnformatted(when.c_str());
            Grade const grade = grade_of(fitted->after.mean);
            big(name(grade), grade_colour(grade));
            int used = 0;
            for (bool patch : fitted->used)
            {
                used += static_cast<int>(patch);
            }
            std::string const detail = std::format("Average colour error {:.1f}, was {:.1f}. {} of 24 patches, {}.", fitted->after.mean,
                                                   fitted->before.mean, used, info(wizard_.target()).name);
            note(detail.c_str());
            scale(fitted->after.mean, fitted->before.mean, -1.0, false);
            if (small_button("Calibrate again...", Look::plain, calibrate))
            {
                wizard_.restart();
                open_calibration();
            }
            ImGui::SameLine();
            if (small_button("View results"))
            {
                wizard_.set_fitted(true);
                wizard_.go(Step::results);
                open_calibration();
            }
            ImGui::SameLine();
            if (small_button("Reset colour", Look::plain, nullptr, "Back to neutral gains and matrix. Undo is offered."))
            {
                session.reset_colour();
            }
        }
        else if (session.calibrated())
        {
            ImGui::TextUnformatted("Calibrated");
            note("From the parameter file. Calibrate again to see the colour error.");
            if (small_button("Calibrate again...", Look::plain, calibrate))
            {
                wizard_.restart();
                open_calibration();
            }
            ImGui::SameLine();
            if (small_button("Reset colour", Look::plain, nullptr, "Back to neutral gains and matrix. Undo is offered."))
            {
                session.reset_colour();
            }
        }
        else
        {
            ImGui::TextUnformatted("Not calibrated");
            note("Colours come straight from the sensor: often dull or tinted. A 24-patch chart and two minutes fix that.");
            if (button("Calibrate colour...", Look::primary, calibrate))
            {
                open_calibration();
            }
            if (session.can_undo_reset())
            {
                ImGui::SameLine();
                if (button("Undo reset"))
                {
                    session.undo_reset();
                }
            }
        }
        end_box();

        ImGui::Spacing();
        section("Compare on the image");
        char const* compare_reason = nullptr;
        if (not session.calibrated())
        {
            compare_reason = "Calibrate colour first.";
        }
        std::array<Choice<Compare>, 3> const compares{{
            {Compare::calibrated, "Calibrated"},
            {Compare::split, "Split", "Drag the line on the image."},
            {Compare::uncalibrated, "Uncalibrated"},
        }};
        Compare compare = compare_shown();
        if (segmented<Compare>("compare", compares, compare, compare_reason))
        {
            compare_ = compare;
            select_tab_ = Tab::live;
        }
        note("Split: drag the line on the image.");
        char const* outline_reason = nullptr;
        if (not session.calibration().corners())
        {
            outline_reason = "Calibrate colour first: the patches come from the last calibration.";
        }
        begin_greyed(outline_reason);
        checkbox("Outline the chart patches", &outline_);
        end_greyed(outline_reason);

        ImGui::Separator();
        if (advanced("fitted_values", "Fitted values"))
        {
            processing::Settings const& settings = display_.settings();
            if (not session.calibrated())
            {
                note("Neutral: gains 1, identity matrix, no black offset.");
            }
            else
            {
                std::string const gains = std::format("Gains          {:.3f}  {:.3f}  {:.3f}", settings.gains[0], settings.gains[1], settings.gains[2]);
                std::string const offsets = std::format("Black offsets  {:.4f}  {:.4f}  {:.4f}", settings.black_offsets[0],
                                                        settings.black_offsets[1], settings.black_offsets[2]);
                mono(gains.c_str());
                mono(offsets.c_str());
                muted("Colour matrix");
                for (std::size_t row_index = 0; row_index < 3; ++row_index)
                {
                    std::string const line = std::format("  {:7.3f} {:7.3f} {:7.3f}", settings.matrix[3 * row_index],
                                                         settings.matrix[3 * row_index + 1], settings.matrix[3 * row_index + 2]);
                    mono(line.c_str());
                }
                note("Saved as KickCam.Gains, KickCam.Matrix and KickCam.BlackOffsets in the parameter file.");
            }
        }
    }

    void App::display_page()
    {
        page_header("Display", "How this window shows the image.");
        ImGui::Spacing();
        info("Display only: the camera and the parameter file are unchanged.");
        ImGui::Spacing();
        std::optional<processing::Layout> layout;
        if (session_)
        {
            layout = session_->layout();
        }

        bool mirror_x = display_.mirror_x();
        bool mirror_y = display_.mirror_y();
        row("Mirror");
        bool mirrored = checkbox("Left-right", &mirror_x);
        ImGui::SetItemTooltip("For a camera whose ReverseX does nothing.");
        half_row();
        mirrored = checkbox("Top-bottom", &mirror_y) or mirrored;
        ImGui::SetItemTooltip("For a camera whose ReverseY does nothing.");
        if (mirrored)
        {
            display_.set_mirror(mirror_x, mirror_y);
        }
        end_row();

        bool automatic = session_ and session_->auto_levels();
        row("Levels");
        char const* auto_reason = no_camera();
        if (auto_reason == nullptr and layout and (*layout == processing::Layout::depth or *layout == processing::Layout::jpeg))
        {
            auto_reason = "Depth and JPEG frames give KickCam no measurement.";
        }
        begin_greyed(auto_reason);
        if (checkbox("Auto levels", &automatic))
        {
            session_->set_auto_levels(automatic);
        }
        end_greyed(auto_reason);
        if (auto_reason == nullptr)
        {
            ImGui::SetItemTooltip("Black and white from the darkest and brightest samples; gamma brings the mean to mid-grey.");
        }
        half_row();
        processing::Interpolation const interpolation = display_.detail().interpolation;
        bool const ycbcr422 = layout and *layout == processing::Layout::bayer
                              and (interpolation == processing::Interpolation::directional
                                   or interpolation == processing::Interpolation::malvar_quad);
        char const* srgb_reason = nullptr;
        if (ycbcr422)
        {
            srgb_reason = UNUSED_BY_422;
        }
        else if (layout and gamma_encoded(*layout))
        {
            srgb_reason = "YUV and JPEG arrive encoded for the screen.";
        }
        else if (layout and *layout == processing::Layout::depth)
        {
            srgb_reason = "Depth shows as colours from near to far.";
        }
        bool srgb = display_.srgb();
        begin_greyed(srgb_reason);
        if (checkbox("sRGB", &srgb))
        {
            display_.set_srgb(srgb);
        }
        end_greyed(srgb_reason);
        end_row();

        char const* level_reason = nullptr;
        if (automatic)
        {
            level_reason = "Auto levels sets it from each frame. Turn auto levels off to set it.";
        }
        else if (layout and *layout == processing::Layout::depth)
        {
            level_reason = "Depth uses the range below.";
        }
        double black = display_.black_level();
        double white = display_.white_level();
        double gamma = display_.gamma();
        row("Black level", level_reason != nullptr);
        begin_greyed(level_reason);
        if (slider("##black", black, 0.0f, BLACK_LEVEL_MAX, 3))
        {
            display_.set_black_level(static_cast<float>(black));
        }
        end_greyed(level_reason);
        end_row();
        row("White level", level_reason != nullptr);
        begin_greyed(level_reason);
        if (slider("##white", white, WHITE_LEVEL_MIN, 1.0f, 3))
        {
            display_.set_white_level(static_cast<float>(white));
        }
        end_greyed(level_reason);
        end_row();
        char const* gamma_reason = level_reason;
        if (ycbcr422)
        {
            gamma_reason = UNUSED_BY_422;
        }
        row("Gamma", gamma_reason != nullptr);
        begin_greyed(gamma_reason);
        if (slider("##gamma", gamma, processing::GAMMA_MIN, processing::GAMMA_MAX, 2))
        {
            display_.set_gamma(static_cast<float>(gamma));
        }
        end_greyed(gamma_reason);
        end_row();

        char const* depth_reason = nullptr;
        if (not layout or *layout != processing::Layout::depth)
        {
            depth_reason = "Only for depth cameras.";
        }
        float unit = 1.0f;
        float offset = 0.0f;
        char const* format = "%.0f";
        if (session_ and session_->metres_per_unit() > 0.0)
        {
            unit = static_cast<float>(session_->metres_per_unit());
            offset = static_cast<float>(session_->metres_offset());
            format = "%.3f m";
        }
        float near = display_.depth_near() * unit + offset;
        float far = display_.depth_far() * unit + offset;
        row("Depth range", depth_reason != nullptr);
        begin_greyed(depth_reason);
        if (ImGui::DragFloatRange2("##depth", &near, &far, 10.0f * unit, offset, 65535.0f * unit + offset, format, format,
                                   ImGuiSliderFlags_AlwaysClamp))
        {
            display_.set_depth_range((near - offset) / unit, (far - offset) / unit);
        }
        end_greyed(depth_reason);
        end_row();

        ImGui::Separator();
        section("Bayer conversion");
        char const* bayer_reason = nullptr;
        if (layout and *layout != processing::Layout::bayer)
        {
            bayer_reason = "Only for Bayer cameras.";
        }
        std::array<Choice<processing::Backend>, BACKENDS.size()> backends = BACKENDS;
        if (not vulkan_refusal_.empty())
        {
            backends[2].reason = vulkan_refusal_.c_str();
        }
        processing::Backend backend = display_.chosen_backend();
        row("Converter");
        if (segmented<processing::Backend>("backend", backends, backend))
        {
            backend_error_.clear();
            result<void, std::string> changed;
            if (session_)
            {
                changed = session_->set_backend(backend);
            }
            else
            {
                changed = display_.set_backend(backend);
                if (changed)
                {
                    changed = plain_.set_backend(backend);
                }
            }
            if (not changed)
            {
                backend_error_ = changed.error();
                log_.error(backend_error_);
            }
        }
        end_row();
        if (not backend_error_.empty())
        {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(vec(colour::BAD), "%s", backend_error_.c_str());
            ImGui::PopTextWrapPos();
        }

        processing::Detail detail = display_.detail();
        std::array<Choice<processing::Interpolation>, INTERPOLATIONS.size()> interpolations = INTERPOLATIONS;
        std::array<std::string, INTERPOLATIONS.size()> refusals;
        if (session_ and session_->last_frame())
        {
            Frame const& frame = *session_->last_frame();
            for (std::size_t i = 0; i < interpolations.size(); ++i)
            {
                auto const admitted = display_.admits(frame.pixel_format, frame.width, frame.height, interpolations[i].value);
                if (not admitted)
                {
                    refusals[i] = admitted.error().message();
                    interpolations[i].reason = refusals[i].c_str();
                }
            }
        }
        row("Demosaic", bayer_reason != nullptr);
        begin_greyed(bayer_reason);
        if (combo("##demosaic", interpolations, detail.interpolation))
        {
            display_.set_detail(detail);
        }
        end_greyed(bayer_reason);
        end_row();
        if (advanced("bayer_advanced"))
        {
            if (bayer_reason == nullptr and ycbcr422 and interpolation == processing::Interpolation::malvar_quad)
            {
                bayer_reason = QUAD_NO_FILTER;
            }
            std::array<Choice<processing::FalseColour>, FALSE_COLOURS.size()> false_colours = FALSE_COLOURS;
            if (ycbcr422 and interpolation == processing::Interpolation::directional)
            {
                false_colours[2].reason = DIRECTIONAL_MEDIAN_ONLY;
            }
            row("False colour", bayer_reason != nullptr);
            begin_greyed(bayer_reason);
            if (combo("##false_colour", false_colours, detail.false_colour))
            {
                display_.set_detail(detail);
            }
            end_greyed(bayer_reason);
            end_row();
            char const* window_reason = bayer_reason;
            if (window_reason == nullptr and detail.false_colour != processing::FalseColour::guided)
            {
                window_reason = "Only with the guided false colour filter.";
            }
            row("Guided window", window_reason != nullptr);
            begin_greyed(window_reason);
            if (combo("##window", WINDOWS, detail.guided_window))
            {
                display_.set_detail(detail);
            }
            end_greyed(window_reason);
            end_row();
        }
        std::string const converter = std::format("In use: {}", display_.backend());
        note(converter.c_str());
    }

    void App::stream_page()
    {
        page_header("Stream", "Frames received and lost.");
        if (not session_)
        {
            no_camera_note("Open a camera to see its stream.");
            return;
        }
        Session& session = *session_;
        ImGui::Spacing();
        Health const health = health_of(session);
        pill(health.text.c_str(), health.tone);
        if (session.flow() == Flow::not_shown)
        {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(vec(colour::BAD), "%s", session.display_error().c_str());
            ImGui::PopTextWrapPos();
        }

        ImGui::BeginGroup();
        big(std::format("{:.1f}", session.fps()).c_str(), colour::INK);
        std::string of = "fps";
        Feature const& rate = session.feature("AcquisitionFrameRate");
        if (rate.readable)
        {
            of = std::format("fps of {:.1f}", rate.real);
        }
        muted(of.c_str());
        ImGui::EndGroup();
        ImGui::SameLine(0.0f, scaled(32.0f));
        ImGui::BeginGroup();
        big(std::format("{:.1f}", session.megabytes_per_second()).c_str(), colour::INK);
        muted("MB/s");
        ImGui::EndGroup();

        std::vector<float> const history(session.fps_history().begin(), session.fps_history().end());
        float top = 1.0f;
        for (float fps : history)
        {
            top = std::max(top, fps * 1.2f);
        }
        ImGui::PlotLines("##fps", history.data(), static_cast<int>(history.size()), 0, nullptr, 0.0f, top,
                         ImVec2(-FLT_MIN, scaled(60.0f)));
        note("Frame rate, last minute");
        StreamStatus const counters = session.counters();
        if (counters.frames_missing_packets > 0 or counters.frames_missed > 0)
        {
            begin_box(Tone::warn);
            std::string const lost = std::format("Since the reset: {} frames missing packets, {} missed", counters.frames_missing_packets,
                                                 counters.frames_missed);
            ImGui::TextUnformatted(lost.c_str());
            ImGui::PushTextWrapPos(0.0f);
            if (session.gev())
            {
                ImGui::TextUnformatted("The network or this host cannot keep up. Try, in order: a smaller packet size, a larger socket "
                                       "receive buffer (net.core.rmem_max), a lower frame rate.");
            }
            else
            {
                ImGui::TextUnformatted("The link or this host cannot keep up. Try a lower frame rate or a smaller image.");
            }
            ImGui::PopTextWrapPos();
            end_box();
        }

        ImGui::Separator();
        section("Frames since reset");
        std::array const rows{
            std::pair{"Complete", counters.frames_complete},
            std::pair{"Missing packets", counters.frames_missing_packets},
            std::pair{"Too large", counters.frames_too_large},
            std::pair{"Aborted", counters.frames_aborted},
            std::pair{"Dropped", counters.frames_dropped},
            std::pair{"Missed", counters.frames_missed},
        };
        if (ImGui::BeginTable("counters", 2, ImGuiTableFlags_SizingStretchProp))
        {
            for (std::size_t i = 0; i < rows.size(); ++i)
            {
                auto const& [name, count] = rows[i];
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                muted(name);
                ImGui::TableSetColumnIndex(1);
                std::string const value = std::format("{}", count);
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(value.c_str()).x);
                if (count > 0 and i > 0)
                {
                    ImGui::TextColored(vec(colour::BAD), "%s", value.c_str());
                }
                else
                {
                    ImGui::TextUnformatted(value.c_str());
                }
            }
            ImGui::EndTable();
        }
        if (small_button("Reset counters"))
        {
            session.reset_counters();
            log_.info("Counters reset.");
        }

        ImGui::Separator();
        section("Transport");
        char const* packet_reason = nullptr;
        if (not session.gev())
        {
            packet_reason = "Only GigE Vision cameras have a packet size.";
        }
        row("Packet size", packet_reason != nullptr);
        float const apply = ImGui::CalcTextSize("Apply").x + scaled(14.0f) + ImGui::GetStyle().ItemSpacing.x;
        ImGui::SetNextItemWidth(-apply);
        begin_greyed(packet_reason);
        ImGui::InputInt("##packet", &session.wanted_packet_size(), 4, 512);
        end_greyed(packet_reason);
        ImGui::SameLine();
        if (small_button("Apply", Look::plain, packet_reason, "The largest packet size to try. Reopens the camera and restarts the stream."))
        {
            session.apply_packet_size();
        }
        end_row("GevSCPSPacketSize");
        StreamStatus const& status = session.status();
        std::string negotiated = "not streaming";
        if (session.streaming() and status.packet_size > 0)
        {
            negotiated = std::format("{} bytes", status.packet_size);
        }
        if (not session.gev())
        {
            negotiated = "GigE Vision only";
        }
        std::string receive = "-";
        if (status.receive_buffer > 0)
        {
            receive = std::format("{:.1f} MiB", status.receive_buffer / 1048576.0);
        }
        std::string block = "-";
        if (session.last_frame())
        {
            block = std::format("{}", session.last_frame()->block_id);
        }
        if (ImGui::BeginTable("transport", 2, ImGuiTableFlags_SizingFixedFit))
        {
            for (auto const& [name, value] : {std::pair{"Negotiated", negotiated}, std::pair{"Receive buffer", receive},
                                              std::pair{"Last block", block}})
            {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                muted(name);
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(value.c_str());
            }
            ImGui::EndTable();
        }

        ImGui::Separator();
        conversion(session);
    }

    void App::conversion(Session& session)
    {
        Display const& display = session.display();
        section("Conversion", display.backend().c_str());
        switch (display.path())
        {
            case Display::Path::none:
            {
                muted("No frame yet.");
                return;
            }
            case Display::Path::shader:
            {
                muted("Uploaded as it is, the OpenGL shader converts it.");
                return;
            }
            case Display::Path::jpeg:
            {
                muted("JPEG: decoded on the CPU, then uploaded.");
                return;
            }
            case Display::Path::widened:
            {
                muted("Packed samples: widened on the CPU, then uploaded.");
                return;
            }
            case Display::Path::selector:
            {
                break;
            }
        }

        Display::Timing const& timing = display.timing();
        if (timing.frames == 0)
        {
            muted("Timing after one second.");
            return;
        }
        bool const cpu = display.backend() == "CPU";
        processing::Completion const& completion = display.completion();
        std::string input = "-";
        std::string output = "-";
        if (not cpu)
        {
            input = placement(completion.source_pinned);
            output = placement(completion.target_pinned);
        }
        if (ImGui::BeginTable("placement", 2, ImGuiTableFlags_SizingFixedFit))
        {
            std::array const rows{
                std::tuple{"Input", input.c_str(), "In place: the GPU reads the camera's frame buffer directly (pinned).\n"
                           "Copied: the frame is first copied into memory the GPU reads (upload)."},
                std::tuple{"Output", output.c_str(), "In place: the GPU writes the image where the display reads it (pinned).\n"
                           "Copied: the image is copied out of GPU memory afterwards (readback)."},
            };
            for (auto const& [name, value, tooltip] : rows)
            {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                muted(name);
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(value);
                ImGui::SetItemTooltip("%s", tooltip);
            }
            ImGui::EndTable();
        }

        if (ImGui::BeginTable("timing", 4, ImGuiTableFlags_SizingFixedFit))
        {
            ImGui::TableSetupColumn("ms");
            ImGui::TableSetupColumn("mean");
            ImGui::TableSetupColumn("min");
            ImGui::TableSetupColumn("max");
            ImGui::TableHeadersRow();
            auto row = [](char const* name, char const* tooltip, Display::Spread const& spread, bool used)
            {
                ImGui::BeginDisabled(not used);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(name);
                ImGui::SetItemTooltip("%s", tooltip);
                for (nanoseconds time : {spread.mean, spread.min, spread.max})
                {
                    ImGui::TableNextColumn();
                    if (used)
                    {
                        ImGui::Text("%.3f", std::chrono::duration<double, std::milli>(time).count());
                    }
                    else
                    {
                        ImGui::TextUnformatted("-");
                    }
                }
                ImGui::EndDisabled();
            };
            row("Upload", "Host time copying the frame into memory the GPU reads.\n0 when the input is in place.",
                timing.upload, not cpu);
            row("Dispatch", "GPU time of the conversion shaders, from the device's timestamps.\nIncludes greens and filter.",
                timing.dispatch, not cpu);
            row("  Greens", "MLRI's first pass, which interpolates green. Part of dispatch.", timing.greens,
                not cpu and timing.greens.max > 0ns);
            row("  Filter", "The false colour filter's own pass after GBTF or MLRI. Part of dispatch.", timing.filter,
                not cpu and timing.filter.max > 0ns);
            row("Readback", "Host time copying the image out of GPU memory.\n0 when the output is in place.",
                timing.readback, not cpu);
            row("Total",
                "Host wall time from submit to the end of wait: upload, dispatch, readback and driver overhead.\n"
                "On the CPU converter, the whole conversion.",
                timing.host, true);
            ImGui::EndTable();
        }
        if (session.fps() > 0.0)
        {
            std::string const between = std::format("{:.3f} ms between frames", 1000.0 / session.fps());
            muted(between.c_str());
            ImGui::SetItemTooltip("A total above it means the conversion cannot keep up with the camera.");
        }
        std::string const over = std::format("Over the last {} frames.", timing.frames);
        note(over.c_str());
    }
}
