#ifndef KICKCAM_TOOLS_UI_SESSION_H
#define KICKCAM_TOOLS_UI_SESSION_H

#include <array>
#include <bitset>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "kickcam/Control.h"
#include "kickcam/Discovery.h"
#include "kickcam/FrameBuffer.h"
#include "kickcam/Parameters.h"
#include "kickcam/Stream.h"
#include "kickcam/camera.h"
#include "kickcam/processing/Auto.h"
#include "kickcam/processing/ColorChecker.h"
#include "kickcam/processing/Format.h"
#include "kickcam/processing/Statistics.h"

#include "Calibration.h"
#include "Display.h"
#include "LoadPreview.h"
#include "Log.h"

namespace kickcam::ui
{
    struct Colour3
    {
        std::array<float, 3> gains{1.0f, 1.0f, 1.0f};
        std::array<float, 9> matrix{processing::IDENTITY};
        std::array<float, 3> black_offsets{};

        bool operator==(Colour3 const&) const = default;
    };

    // Who sets exposure, or the white balance gains: off is by hand.
    enum class Owner
    {
        off,
        camera,
        kickcam,
    };

    // What KickCam's white balance measures.
    enum class BalanceOn
    {
        grey_areas,     // the zones of the whole frame that already look nearly grey
        shades_of_grey, // the whole frame, bright surfaces weighing most
        grey_edge,      // the gradients of the whole frame
        area,           // an area the user picks on something white or grey
    };

    // How the last one-shot balance ended.
    enum class Balanced
    {
        none,
        running,
        settled,
        no_sample,   // no area picked, or the frame cannot be measured
        no_estimate, // the samples gave no gains
        limit,       // the most steps without settling
    };

    char const* explain(Balanced outcome);

    // What the last KickCam balance step measured, for an overlay.
    struct BalanceOverlay
    {
        BalanceOn on;
        uint32_t width;  // of the frame measured
        uint32_t height;
        std::size_t grid;                                           // grey_areas
        std::bitset<processing::ZONES * processing::ZONES> grey;    // grey_areas
        bool enough{false};                                         // grey_areas: false balances on the whole image
        std::array<float, processing::ZONES * processing::ZONES> weight{}; // shades_of_grey, grey_edge: 1 for the heaviest zone
        processing::Region area{};                                  // area
    };

    // What a started stream delivers.
    enum class Flow
    {
        stopped,   // or starting, stopping
        waiting,   // for the first frame since the start
        flowing,
        stalled,   // no frame for longer than stall()
        not_shown, // the last frame received could not be shown
        lost,      // the camera stopped answering
    };

    enum class Next
    {
        stay,
        reopen, // with launch()
    };

    struct Feature
    {
        genapi::Node* node{nullptr};
        bool shapes_payload{false};
        bool readable{false};
        bool writable{false};
        double real{0.0};
        double real_min{0.0};
        double real_max{0.0};
        int64_t integer{0};
        int64_t integer_min{0};
        int64_t integer_max{0};
        int64_t integer_inc{1};
        bool boolean{false};
        std::string entry;
        std::vector<std::string> entries;
    };

    // A load the camera refused some settings of.
    struct PartialLoad
    {
        std::size_t written;
        std::size_t total;
        std::vector<std::string> failed; // the refused features, each with the reason
    };

    // Where the camera stands against its parameter file: a reopen carries it to the next session.
    struct ParameterFile
    {
        std::string path;
        bool dirty{false};
        std::optional<std::chrono::system_clock::time_point> saved_at;
        bool loaded{false};
        std::optional<PartialLoad> partial_load;
        std::vector<Setting> baseline;
    };

    struct Launch
    {
        Discovered found;
        CameraOptions options;
        bool start{true};
        Colour3 colour{}; // of the display
        std::optional<ParameterFile> carried{}; // the parameter file state of the session reopened
    };

    // A parameter file read and checked, waiting for the user to load it.
    struct PendingLoad
    {
        std::string path;
        std::vector<Setting> settings; // camera parameters and KickCam.* colour lines
        std::vector<Difference> differences;
    };

    // One open camera: acquisition, the features the panel pages show, KickCam's automatic controls, colour
    // calibration and the parameter file. Each feature read costs a camera round trip: refresh after writes and
    // acquisition changes.
    class Session
    {
    public:
        // plain shows the frames without the colour calibration, for comparisons.
        Session(Launch launch, std::unique_ptr<AnyCamera> camera, Display& display, Display& plain, Log& log);

        ~Session();
        Session(Session const&) = delete;
        Session& operator=(Session const&) = delete;

        Launch const& launch() const;
        std::string const& name() const;
        std::string const& transport() const;
        std::string const& address() const;
        genapi::NodeMap& features();
        bool gev() const;

        // Runs the camera and takes the newest frame. Call once per GUI frame.
        void poll();
        Next take_next();

        void start();
        void stop();
        bool acquiring() const; // started or starting
        bool changing() const;  // a start or stop under way
        bool streaming() const;
        bool locked() const;    // until a stop ends
        // Runs change now when stopped. Otherwise stops, runs it once the stop ends, then starts again; changes made
        // meanwhile join it.
        void restart_with(std::string_view what, std::function<void()> change);
        bool applying() const; // from restart_with() until the stream runs again
        // Streaming locks it: writing it restarts the stream.
        bool needs_restart(Feature const& feature) const;
        // By name, for features outside feature().
        bool needs_restart(std::string_view name, bool writable) const;
        // Why Start cannot run now, nullptr when it can.
        char const* start_blocked() const;
        // Why KickCam's own adjustment keeps a feature from a hand edit now, nullptr when it does not.
        char const* driven(std::string_view name) const;

        Feature& feature(std::string_view name);
        void refresh(Feature& feature);
        void refresh_all();
        // Counts refresh_all(): other views of the features re-read them when it changes.
        uint64_t refreshes() const;
        void write(Feature& feature, double value);
        void write(Feature& feature, int64_t value);
        void write(Feature& feature, bool value);
        void write(Feature& feature, std::string const& entry);
        // Width, Height and centred offsets, even to keep the Bayer pattern.
        void set_resolution(int64_t width, int64_t height);
        // A write to any feature, by text, such as the wizard's fixes.
        result<void> write_text(std::string_view feature, std::string_view text);
        // Changed elsewhere: the Features tab, a load.
        void changed();

        Owner exposure_owner() const;
        void set_exposure_owner(Owner owner);
        Owner balance_owner() const;
        void set_balance_owner(Owner owner);
        bool balance_adjustable() const;
        std::array<result<Reading>, 3> const& balance() const;
        void write_balance(Colour colour, double gain);
        // Restores the gains read at open, then steps on the reference until settled.
        void balance_once();
        bool balancing_once() const;
        Balanced balanced_once() const;
        // Frame coordinates. Without a choice, a centred square.
        BalanceOn balance_on() const;
        void set_balance_on(BalanceOn on);
        std::optional<processing::Region> const& reference() const;
        std::size_t grey_grid() const; // areas along each axis
        void set_grey_grid(std::size_t grid);
        // Kept once balancing stops; cleared by a change of what the balance measures.
        std::optional<BalanceOverlay> const& balance_overlay() const;
        // Balances on it from now on: balance_on() turns to area.
        void set_reference(processing::Region region);

        // KickCam measures frames of this layout: none before the first frame.
        std::optional<processing::Layout> layout() const;
        bool auto_levels() const;
        void set_auto_levels(bool on);
        double metres_per_unit() const;
        double metres_offset() const;

        Display& display();
        // Rebuilds the Bayer converters of both displays without stopping the camera. On failure keeps the converters.
        result<void, std::string> set_backend(processing::Backend backend);
        // Shows frames on the plain display too, while a comparison needs it.
        void set_compare(bool on);

        Calibration& calibration();
        void start_measuring();
        bool measuring() const;
        void cancel_measuring();
        // True once when a measurement ended with a fit, applied to the display.
        bool take_fitted();
        // The display's colour before the last measurement or reset.
        void discard_fit();
        bool calibrated() const;
        bool colour_from_fit() const; // a fit of this session, rather than a parameter file
        std::chrono::system_clock::time_point fitted_at() const;
        void reset_colour();
        bool can_undo_reset() const;
        void undo_reset();
        // Looks at the chart in a frame four times a second while on.
        void set_looking(bool on);
        std::optional<result<Sighting>> const& sighting() const;

        Flow flow() const;
        // Seconds since the last frame received: meaningful once a frame arrived.
        double frame_age() const;
        // A triggered or long exposure stays below it.
        std::chrono::duration<double> stall() const;
        std::string const& display_error() const; // of the last frame received, empty once it showed
        double fps() const; // frames received complete
        double megabytes_per_second() const;
        std::string const& health() const; // empty when the last second was healthy
        StreamStatus counters() const;     // since the last reset
        StreamStatus const& status() const;
        void reset_counters();
        std::deque<float> const& fps_history() const; // one per second, the last minute
        std::optional<Frame> const& last_frame() const;
        int& wanted_packet_size();
        void apply_packet_size();

        // Frame coordinates under the cursor: its samples read from the next frame.
        void set_hover(std::optional<processing::Point> at);
        std::string const& readout() const;
        std::array<float, processing::BINS> const& histogram() const;
        // Red, green and blue over the same bins and total as histogram(); all zero unless colour_histogram().
        std::array<std::array<float, processing::BINS>, 3> const& channel_histograms() const;
        bool colour_histogram() const; // false for mono frames
        float clipped() const; // share of the samples in the top bin
        // False before the first histogram and for frames it cannot measure, such as depth.
        bool histogram_measured() const;
        // Measured on the image as shown, for JPEG and YUV frames, not on the raw samples.
        bool histogram_decoded() const;
        // The histogram measures this area of the frame, or the whole frame without one.
        void set_histogram_area(std::optional<processing::Region> area);
        bool histogram_of_area() const;

        // Writes the next frame shown to the folder: <camera>-<frame ID>-raw.bin, its bytes as received, -raw.txt, its
        // format and the camera settings as save() writes them, and -displayed.png, the image as shown. A stop cancels it.
        void snapshot(std::string folder);
        bool snapshot_pending() const;

        std::string const& file() const;
        void set_file(std::string path);
        bool save();
        result<PendingLoad> prepare_load(std::string const& path);
        // Stops a streaming camera, loads, then starts it again.
        void load(PendingLoad pending);
        bool dirty() const;
        // Of the last save or complete load.
        std::optional<std::chrono::system_clock::time_point> const& saved_at() const;
        bool loaded() const; // the last of them was a load
        // Of the last load, until a save or a complete load.
        std::optional<PartialLoad> const& partial_load() const;
        // The parameters at the last open, save or load, for "changed" marks.
        std::vector<Setting> const& baseline() const;

    private:
        Feature const& find(std::string_view name) const;
        template<typename T, typename U>
        bool read(genapi::Node const& node, result<T> const& value, U& into);
        void report(genapi::Node const& node, result<void> const& written);
        int64_t on_grid(Feature const& feature, int64_t value) const;
        void refresh_balance();
        // Abandons the camera and stops it once.
        void lose();
        void adjust_exposure(Frame const& frame);
        void adjust_white_balance(Frame const& frame);
        void adjust_tone(Frame const& frame);
        void show(Frame const& frame);
        // Gives the held frame back to the stream once its conversion shows.
        void finish_showing(Stream& stream);
        void measure_histogram(Frame const& frame); // raw samples
        void measure_shown(Frame const& frame);     // the decoded image, after the frame went back to the stream
        void tally(Frame const& area);
        void write_snapshot(Frame const& frame);
        ParameterSnapshot parameters();
        void apply(PendingLoad const& pending);
        Colour3 colour() const;
        void set_colour(Colour3 const& colour);
        // Waits a bounded time for the conversions, then forgets the held frame: before its buffers go or restart.
        void settle();
        void allocate(std::size_t size);
        void pin();
        void unpin();

        Launch launch_;
        std::string name_;
        std::string transport_;
        std::string address_;
        std::vector<FrameBuffer> buffers_; // before camera_: its stream writes here until it is destroyed
        std::unique_ptr<AnyCamera> camera_;
        Display& display_;
        Display& plain_;
        Log& log_;

        std::vector<Feature> features_;
        bool auto_exposure_{false};
        processing::AutoExposure exposure_auto_;
        bool auto_white_balance_{false};
        processing::AutoWhiteBalance balance_auto_;
        int balance_steps_{0};
        Balanced balanced_{Balanced::none};
        std::optional<std::array<double, 3>> balance_reference_; // red, green and blue gains at the first read
        BalanceOn balance_on_{BalanceOn::grey_areas};
        std::optional<BalanceOverlay> balance_overlay_;
        std::optional<processing::Region> reference_;
        std::array<result<Reading>, 3> balance_;
        bool auto_tone_{false};
        processing::AutoTone tone_auto_;
        bool compare_{false};

        Calibration calibration_;
        bool fitted_{false};
        bool colour_from_fit_{false};
        std::chrono::system_clock::time_point fitted_at_{};
        Colour3 colour_before_;
        std::optional<Colour3> undo_;
        bool looking_{false};
        steady_clock::time_point looked_at_{};
        std::optional<result<Sighting>> sighting_;

        int wanted_packet_size_;
        bool acquiring_{false};
        bool changing_{false};
        std::function<void()> after_stop_;
        bool applying_{false};
        std::size_t failed_changes_{0}; // errors logged by the change of the last restart
        bool lost_{false};
        Next next_{Next::stay};

        StreamStatus status_{};
        StreamStatus counted_from_{};
        StreamStatus second_from_{};
        std::string health_;
        std::optional<Frame> last_frame_;
        std::optional<std::span<uint8_t>> held_; // a frame buffer a conversion still reads
        bool stalled_{false};                    // since a conversion outlasted show()
        std::optional<steady_clock::time_point> frame_at_; // of the last frame received since the start
        std::string display_error_;
        steady_clock::time_point fps_since_{steady_clock::now()};
        double fps_{0.0};
        std::deque<float> fps_history_;

        std::optional<processing::Point> hover_;
        std::string readout_;
        std::vector<uint16_t> scratch_;
        std::array<float, processing::BINS> histogram_{};
        std::array<std::array<float, processing::BINS>, 3> channel_histograms_{};
        bool colour_histogram_{false};
        bool histogram_decoded_{false};
        std::vector<uint8_t> shown_;
        float clipped_{0.0f};
        bool histogram_measured_{false};
        std::optional<processing::Region> histogram_area_;
        uint64_t histogram_frames_{0};

        double metres_per_unit_{0.0};
        double metres_offset_{0.0};
        uint64_t refreshes_{0};

        std::string snapshot_folder_; // empty without a snapshot to take

        std::string file_;
        bool dirty_{false};
        std::optional<std::chrono::system_clock::time_point> saved_at_;
        bool loaded_{false};
        std::optional<PartialLoad> partial_load_;
        std::vector<Setting> baseline_;
        std::vector<Setting> remembered_;
    };
}

#endif
