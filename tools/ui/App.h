#ifndef KICKCAM_TOOLS_UI_APP_H
#define KICKCAM_TOOLS_UI_APP_H

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "kickcam/Opening.h"
#include "kickcam/Parameters.h"
#include "kickcam/camera.h"
#include "kickcam/duration.h"

#include "Display.h"
#include "Features.h"
#include "GuiApp.h"
#include "LiveView.h"
#include "Log.h"
#include "Checks.h"
#include "Picker.h"
#include "Results.h"
#include "Session.h"
#include "Theme.h"
#include "Wizard.h"

namespace pfd
{
    class open_file;
    class save_file;
    class select_folder;
}

namespace kickcam::ui
{
    enum class Page
    {
        capture,
        colour,
        display,
        stream,
    };

    enum class Tab
    {
        live,
        features,
        calibration,
        log,
    };

    enum class LogFilter
    {
        all,
        problems,
        errors,
    };

    enum class Compare
    {
        calibrated,
        split,
        uncalibrated,
    };

    enum class HistogramView
    {
        luma,
        rgb,
    };

    enum class Mode
    {
        beginner,
        expert,
    };

    enum class Modal
    {
        none,
        picker,
        load,
        keys,
        about,
        licences,
        leave,
        path,
        unsaved,
    };

    // What waits on the unsaved changes question.
    enum class Leaving
    {
        open,
        close,
        quit,
    };

    // What a chosen file is for.
    enum class Purpose
    {
        save_as,
        load,
        chart,
        snapshot, // a folder, then a snapshot to it
    };

    // Where the wizard's white balance on the chart stands.
    enum class Balancing
    {
        waiting,
        running,
        done,
        failed, // ended without settling
    };

    ImU32 grade_colour(Grade grade);

    struct Health
    {
        Tone tone;
        std::string text;
    };

    // The stream's state for the status bar and the Stream page.
    Health health_of(Session const& session);

    // The window: menu, toolbar, task pages, centre tabs and status bar around one camera session.
    class App
    {
    public:
        App(GuiApp& gui, Display& display, Display& plain, CameraOptions options, milliseconds timeout);
        ~App();

        App(App const&) = delete;
        App& operator=(App const&) = delete;

        // Keeps the camera open now until the new one opens, unless it is the same camera.
        void open(Launch launch);
        void show_picker();
        // Quits at the end of the frame, or first asks about unsaved changes.
        void quit();
        // One GUI frame. False once the user quits.
        bool frame();

    private:
        // App.cc
        void step_opening();
        void poll();
        void shortcuts();
        void menu_bar();
        void toolbar();
        void camera_chip();
        void file_box();
        void body();
        void panel();
        void centre();
        void live_tab();
        // A strip above an image. What is drawn between begin and end sits on its left, the values under the cursor on its right.
        void begin_view_toolbar();
        void end_view_toolbar();
        void live_toolbar();
        void histogram(ImVec2 corner); // the box's top right corner
        void live_overlays();
        void empty_view();
        void status_bar();
        void modals();
        void picker_modal();
        void load_modal();
        void log_tab();
        void keys_modal();
        void about_modal();
        void licences_modal();
        void leave_modal();
        void path_modal();
        void unsaved_modal();
        // Runs it now, or asks first when the camera has unsaved changes.
        void leave(Leaving leaving);
        void proceed();
        void end_session();
        // Logs why, then shows the picker with it.
        void fail_open(Launch launch, std::string const& reason);
        void dialogs();
        void start_stop();
        void save();
        void load();
        // To the folder of the last one, after asking for it the first time.
        void snapshot();
        char const* snapshot_reason() const;
        void choose_file(Purpose purpose);
        void chosen(Purpose purpose, std::string const& path);
        void prepare_load(std::string const& path);
        void remember_recent(std::string const& path);
        char const* no_camera() const;
        char const* start_reason() const;
        char const* calibrate_reason() const;

        // Pages.cc
        void capture_page();
        // What KickCam's white balance measures. Refusal says why it cannot run on this camera.
        void balance_measure(char const* refusal);
        void colour_page();
        void display_page();
        void stream_page();
        void conversion(Session& session);
        void control(Feature& feature, char const* reason, bool milliseconds = false);
        void feature_row(char const* label, char const* name, char const* reason, bool milliseconds = false);
        void resolution_control(char const* reason);
        char const* exposure_reason(Feature const& feature) const;

        // CalibrationTab.cc
        struct Footer
        {
            char const* why{""};
            std::string next{"Next"};
            char const* reason{nullptr};
            Look look{Look::primary};
            std::function<void()> on_next; // the next step when empty
            char const* extra{nullptr};
            char const* extra_reason{nullptr};
            char const* extra_tooltip{nullptr};
            std::function<void()> on_extra;
        };

        void open_calibration();
        void request_close_calibration();
        void close_calibration(bool restore);
        void calibration_tab();
        void stepper();
        void go(Step step);
        void next_step();
        // Re-reads the camera values the current step shows, after a write or a step change.
        void read_step_values();
        Footer target_step();
        Footer print_step();
        Footer camera_step();
        Footer frame_step();
        Footer exposure_step();
        Footer measure_step();
        Footer results_step();
        Footer save_step();
        void wizard_view();
        void fix(std::string const& feature, std::string const& value);
        // The first camera auto mode that would change the measured frames, nullptr when none is on.
        char const* camera_auto() const;
        Compare compare_shown() const;
        void scale(double after, double before, double worst, bool labelled);

        GuiApp& gui_;
        Display& display_;
        Display& plain_;
        CameraOptions options_;
        Log log_;
        Picker picker_;
        Features features_;
        LiveView live_;
        LiveView wizard_view_;

        std::unique_ptr<Opening<AnyCamera>> opening_;
        Launch opening_launch_;
        steady_clock::time_point opening_since_{};
        std::unique_ptr<Session> session_;
        uint64_t sessions_{0}; // counts the sessions opened, to tell them apart
        Leaving leaving_{Leaving::quit};
        std::optional<Launch> leaving_to_; // for Leaving::open
        std::optional<Launch> failed_reopen_; // opening this camera again from the picker carries its state
        std::string vulkan_refusal_; // why no Vulkan device converts here, empty when one does
        std::string backend_error_;  // of the last converter choice

        Page page_{Page::capture};
        Tab tab_{Tab::live};
        std::optional<Tab> select_tab_;
        LogFilter log_filter_{LogFilter::all};
        Mode mode_{Mode::beginner};
        bool mode_changed_{false};
        HistogramView histogram_view_{HistogramView::rgb};
        Compare compare_{Compare::calibrated};
        Compare result_compare_{Compare::split};
        bool outline_{false};
        bool picking_{false};
        bool balance_overlay_{true}; // what the last white balance step measured, on the live view
        bool quit_{false};

        Modal modal_{Modal::none};
        std::size_t licence_{0};
        bool histogram_shown_{true};
        std::optional<result<PendingLoad>> pending_load_;
        std::unique_ptr<pfd::save_file> save_dialog_;
        std::unique_ptr<pfd::open_file> open_dialog_;
        std::unique_ptr<pfd::select_folder> folder_dialog_;
        std::string snapshot_folder_;
        Purpose dialog_purpose_{Purpose::save_as};
        uint64_t dialog_session_{0};
        std::array<char, 512> typed_path_{};
        std::vector<std::string> recent_;

        bool calibration_open_{false};
        Wizard wizard_;
        std::vector<Setting> prepared_; // camera values before the wizard's fixes, to restore
        Balancing balancing_{Balancing::waiting};
        State exposure_state_{State::wait};
        double exposure_wanted_{0.0};
        bool measure_started_{false};
        bool step_values_stale_{true};
        uint64_t step_values_generation_{0};
        std::vector<FeatureText> prepared_now_;
        std::string relies_;
        bool card_balanced_{false};
        bool wizard_saved_{false};
        std::chrono::system_clock::time_point wizard_saved_at_{};
    };
}

#endif
