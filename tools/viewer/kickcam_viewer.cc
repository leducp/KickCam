#include <argparse/argparse.hpp>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <csignal>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "imgui.h"

#include "kickcam/Control.h"
#include "kickcam/Discovery.h"
#include "kickcam/Error.h"
#include "kickcam/FrameBuffer.h"
#include "kickcam/camera.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/processing/Auto.h"
#include "kickcam/processing/Format.h"
#include "kickcam/processing/Statistics.h"
#include "kickcam/version.h"

#include "Calibration.h"
#include "Display.h"
#include "GuiApp.h"
#include "Labels.h"
#include "Log.h"
#include "Picker.h"
#include "Pixels.h"
#include "Settings.h"
#include "finish.h"

using namespace kickcam;

namespace
{
    constexpr int BUFFERS = 8;
    constexpr std::size_t MAX_PAYLOAD_SIZE = 1 << 28;

    volatile std::sig_atomic_t interrupted = 0;

    constexpr std::array<char const*, 22> FEATURES{"PixelFormat", "BinningHorizontal", "BinningVertical", "BinningHorizontalMode",
                                                   "BinningVerticalMode", "Width", "Height", "OffsetX", "OffsetY", "FrameSize",
                                                   "AcquisitionFrameRateEnable", "AcquisitionFrameRate", "ExposureAuto", "ExposureTime",
                                                   "GainAuto", "Gain", "Gamma", "BalanceWhiteAuto", "ReverseX", "ReverseY", "WidthMax",
                                                   "HeightMax"};

    // Changing these features can change PayloadSize. Stop acquisition before writing them.
    constexpr std::size_t PAYLOAD_FEATURES = 10;

    struct Resolution
    {
        int64_t width;
        int64_t height;
    };

    constexpr std::array<Resolution, 8> RESOLUTIONS{{
        {1920, 1080}, {1280, 1024}, {1280, 960}, {1280, 720}, {1024, 768}, {800, 600}, {640, 480}, {320, 240},
    }};

    constexpr uint32_t REFERENCE_SIZE = 64;
    constexpr int BALANCE_STEPS = 30; // the most measurements of a one-shot balance, which ends once settled

    constexpr double HIGHLIGHTS = 0.02;
    constexpr double ENCODED_TARGET = 110.0 / 255.0; // mid-grey on samples encoded for the screen
    constexpr double LINEAR_TARGET = 0.18;
    constexpr processing::Exposure UNBOUNDED{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};

    constexpr std::array<char const*, 3> COLOUR_NAMES{"Red", "Green", "Blue"};
    constexpr std::array<char const*, 6> INTERPOLATION_NAMES{"bilinear", "Malvar-He-Cutler", "GBTF", "MLRI", "directional 4:2:2",
                                                             "Malvar 4:2:2"};
    constexpr char const* UNUSED_BY_422 = "No effect with a 4:2:2 demosaic: it converts through the sRGB curve at gamma 1,\n"
                                          "without false colour filter.";

    char const* placement(bool pinned)
    {
        if (pinned)
        {
            return "in place";
        }
        return "copied";
    }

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

    struct Launch
    {
        Discovered found;
        CameraOptions options;
        bool start{true};
    };

    enum class Next
    {
        stay,
        close,
        reopen, // with launch()
    };

    // Each feature read costs a camera round trip. Refresh after writes and acquisition changes.
    class Viewer
    {
    public:
        Viewer(Launch launch, std::unique_ptr<AnyCamera> camera, viewer::Display& display, viewer::Log& log)
            : launch_{std::move(launch)}
            , camera_{std::move(camera)}
            , display_{display}
            , log_{log}
            , wanted_packet_size_{launch_.options.gev_stream.packet_size}
        {
            Discovered const& found = launch_.found;
            name_ = name_of(found.info);
            if (not found.source.empty())
            {
                name_ = found.source;
            }
            detail_ = found.spec.substr(found.spec.find(':') + 1);
            if (not found.location.empty())
            {
                detail_ = found.location;
            }
            if (not found.info.serial.empty())
            {
                detail_ = std::format("serial {}, {}", found.info.serial, detail_);
            }
            model_ = name_of(found.info);
            log_.info(std::format("opened {}: {} backend, {}", model_, found.spec.substr(0, found.spec.find(':')), detail_));
            converter_ = display_.backend();
            log_.info(std::format("converter: {}", converter_));
            std::string file = found.info.serial;
            if (file.empty())
            {
                file = found.info.model;
            }
            settings_.set_file(std::format("{}.txt", file));
            for (std::size_t i = 0; i < FEATURES.size(); ++i)
            {
                features_[i].node = features().get(FEATURES[i]);
                features_[i].shapes_payload = i < PAYLOAD_FEATURES;
            }
            exposure_ = find("ExposureTime");
            gain_ = find("Gain");
            auto* coordinate = features().get<genapi::Enumeration>("Scan3dCoordinateSelector");
            if (coordinate != nullptr and coordinate->access().transform(genapi::writable).value_or(false))
            {
                report(*coordinate, "CoordinateC", coordinate->set("CoordinateC"));
            }
            refresh_all();
        }

        ~Viewer()
        {
            unpin();
            log_.info(std::format("closed {}", model_));
        }

        Viewer(Viewer const&) = delete;
        Viewer& operator=(Viewer const&) = delete;

        void start()
        {
            settings_.remember(features());
            auto size = payload_size(features());
            if (not size)
            {
                log_.error(std::format("PayloadSize: {}", size.error().message()));
                return;
            }
            if (*size > MAX_PAYLOAD_SIZE)
            {
                log_.error(std::format("PayloadSize: {} is above {}", *size, MAX_PAYLOAD_SIZE));
                return;
            }
            if (*size != payload_size_)
            {
                log_.info(std::format("PayloadSize {} -> {}", payload_size_, *size));
                payload_size_ = *size;
            }
            log_.info("starting acquisition");
            if (buffers_.empty() or buffers_.front().size() != *size)
            {
                allocate(*size);
            }
            std::vector<std::span<uint8_t>> const spans(buffers_.begin(), buffers_.end());
            camera_->start(spans);
            acquiring_ = true;
            changing_ = true;
            status_ = {};
            counted_from_ = {};
            second_from_ = {};
        }

        void stop()
        {
            log_.info("stopping acquisition");
            camera_->stop();
            acquiring_ = false;
            changing_ = true;
        }

        Launch const& launch() const
        {
            return launch_;
        }

        void poll()
        {
            auto stepped = camera_->step();
            if (not stepped and stepped.error() != Errc::again)
            {
                log_.error(std::format("camera: {}", stepped.error().message()));
            }
            // A failed start or stop has finished once a later step succeeds.
            if (changing_ and stepped)
            {
                changing_ = false;
                bool const starting = acquiring_;
                acquiring_ = camera_->stream() != nullptr;
                if (acquiring_)
                {
                    wanted_packet_size_ = camera_->stream()->status().packet_size;
                    log_.info("acquisition started");
                }
                else if (starting)
                {
                    log_.error("acquisition did not start");
                }
                else
                {
                    log_.info("acquisition stopped");
                }
                refresh_all();
                // start() sets acquiring_ before the stream exists: nothing after it may read the stream.
                if (reload_ and not acquiring_)
                {
                    reload_ = false;
                    std::string message;
                    settings_.load(features(), message, display_);
                    if (not message.empty())
                    {
                        log_.error(message);
                    }
                    start();
                }
            }

            auto const now = steady_clock::now();
            if (now - fps_since_ >= 1s)
            {
                fps_ = (returned(status_) - returned(second_from_)) / std::chrono::duration<double>(now - fps_since_).count();
                auto healthy = check(second_from_, status_, {.incomplete = 0.0, .missed = 0.0, .dropped = 0.0});
                health_.clear();
                if (not healthy)
                {
                    health_ = healthy.error().detail;
                }
                report_frame_errors();
                second_from_ = status_;
                fps_since_ = now;
            }

            Stream* stream = camera_->stream();
            if (stream == nullptr)
            {
                return;
            }
            auto latest = newest(*stream, buffers_.size());
            status_ = stream->status();
            if (not latest)
            {
                if (latest.error() != Errc::timeout)
                {
                    log_.error(std::format("stream: {}", latest.error().message()));
                }
                return;
            }
            last_frame_ = *latest;
            if (calibration_.running() and calibration_.add(*latest))
            {
                processing::ColorFit const& fitted = *calibration_.fitted();
                display_.set_colour(fitted.gains, fitted.matrix, fitted.black_offsets);
            }
            if (auto_tone_)
            {
                adjust_tone(*latest);
            }
            if (latest->width != display_.width() or latest->height != display_.height())
            {
                reference_.reset();
            }
            // The OBSBOT Meet SE can send incomplete frames after a mode change. Keep the last good image.
            auto shown = display_.show(*latest);
            if (not shown)
            {
                log_.error(std::format("frame {} not shown: {}", latest->block_id, shown.error()), "frame not shown");
            }
            if (display_.backend() != converter_)
            {
                converter_ = display_.backend();
                log_.info(std::format("converter: {}", converter_));
            }
            adjust_exposure(*latest);
            adjust_white_balance(*latest);
            stream->queue(latest->buffer);
        }

        Next draw(float scale)
        {
            ImGuiStyle const& style = ImGui::GetStyle();
            float const bar = ImGui::GetFrameHeight() * 0.75f;
            float right = bar + style.ItemSpacing.x;
            if (show_statistics_)
            {
                right += 340.0f * scale + style.ItemSpacing.x;
            }
            ImGui::BeginChild("controls", ImVec2(380.0f * scale, 0.0f), ImGuiChildFlags_Borders);
            draw_controls();
            ImGui::EndChild();
            ImGui::SameLine();
            ImGui::BeginGroup();
            ImGui::BeginChild("image", ImVec2(-right, -250.0f * scale));
            if (ImGui::BeginTabBar("views"))
            {
                if (ImGui::BeginTabItem("Live view"))
                {
                    draw_image();
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Settings"))
                {
                    std::string message;
                    if (settings_.draw(features(), message, locked(), display_))
                    {
                        refresh_all();
                    }
                    if (not message.empty())
                    {
                        log_.error(message);
                    }
                    if (settings_.take_load_request())
                    {
                        reload_ = true;
                        stop();
                    }
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
            ImGui::EndChild();
            ImGui::BeginChild("log", ImVec2(-right, 0.0f), ImGuiChildFlags_Borders);
            log_.draw();
            ImGui::EndChild();
            ImGui::EndGroup();
            ImGui::SameLine();
            char const* arrow = "<###statistics bar";
            char const* tooltip = "Show the stream and conversion statistics.";
            if (show_statistics_)
            {
                arrow = ">###statistics bar";
                tooltip = "Hide the statistics.";
            }
            if (ImGui::Button(arrow, ImVec2(bar, -FLT_MIN)))
            {
                show_statistics_ = not show_statistics_;
            }
            ImGui::SetItemTooltip("%s", tooltip);
            if (show_statistics_)
            {
                ImGui::SameLine();
                ImGui::BeginChild("statistics", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
                draw_statistics();
                ImGui::EndChild();
            }
            return std::exchange(next_, Next::stay);
        }

    private:
        genapi::NodeMap& features()
        {
            return camera_->features();
        }

        void allocate(std::size_t size)
        {
            unpin();
            buffers_.assign(BUFFERS, FrameBuffer(size));
            std::size_t pinned = 0;
            result<void> refused;
            for (FrameBuffer& buffer : buffers_)
            {
                auto done = display_.pin(buffer);
                if (done)
                {
                    ++pinned;
                }
                else
                {
                    refused = done;
                }
            }
            if (refused)
            {
                log_.info(std::format("pinned {} frame buffers of {} bytes in {}", pinned, size, converter_));
                return;
            }
            log_.error(std::format("pinned {} of {} frame buffers in {}: {}; the others are copied", pinned, buffers_.size(),
                                   converter_, refused.error().message()));
        }

        void unpin()
        {
            for (FrameBuffer& buffer : buffers_)
            {
                display_.unpin(buffer);
            }
        }

        gev::Device* gev_device()
        {
            return dynamic_cast<gev::Device*>(&camera_->device());
        }

        // Parameters stay locked until a stop ends.
        bool locked() const
        {
            return acquiring_ or changing_;
        }

        Feature* find(std::string_view name)
        {
            for (std::size_t i = 0; i < FEATURES.size(); ++i)
            {
                if (FEATURES[i] == name)
                {
                    return &features_[i];
                }
            }
            return nullptr;
        }

        template<typename T, typename U>
        bool read(genapi::Node const& node, result<T> const& value, U& into)
        {
            if (not value)
            {
                log_.error(std::format("{}: {}", node.name(), value.error().message()));
                return false;
            }
            into = U{*value};
            return true;
        }

        template<typename T>
        void report(genapi::Node const& node, T const& value, result<void> const& written)
        {
            if (not written)
            {
                log_.error(std::format("{} = {}: {}", node.name(), value, written.error().message()), node.name());
                return;
            }
            log_.info(std::format("{} = {}", node.name(), value), node.name());
        }

        void refresh(Feature& feature)
        {
            feature.readable = false;
            feature.writable = false;
            if (feature.node == nullptr)
            {
                return;
            }
            auto access = feature.node->access();
            if (not access)
            {
                log_.error(std::format("{}: {}", feature.node->name(), access.error().message()));
                return;
            }
            if (not genapi::readable(*access))
            {
                return;
            }

            genapi::Node const& node = *feature.node;
            bool readable = false;
            if (auto* real = dynamic_cast<genapi::Float*>(feature.node))
            {
                readable = read(node, real->get(), feature.real) and read(node, real->min(), feature.real_min)
                           and read(node, real->max(), feature.real_max);
            }
            else if (auto* integer = dynamic_cast<genapi::Integer*>(feature.node))
            {
                readable = read(node, integer->get(), feature.integer) and read(node, integer->min(), feature.integer_min)
                           and read(node, integer->max(), feature.integer_max) and read(node, integer->inc(), feature.integer_inc);
                feature.integer_inc = std::max<int64_t>(feature.integer_inc, 1);
            }
            else if (auto* boolean = dynamic_cast<genapi::Boolean*>(feature.node))
            {
                readable = read(node, boolean->get(), feature.boolean);
            }
            else if (auto* enumeration = dynamic_cast<genapi::Enumeration*>(feature.node))
            {
                readable = read(node, enumeration->get(), feature.entry);
                feature.entries.clear();
                for (genapi::EnumEntry const* entry : enumeration->entries())
                {
                    auto entry_access = entry->access();
                    if (entry_access and genapi::readable(*entry_access))
                    {
                        feature.entries.push_back(entry->name());
                    }
                }
            }
            feature.readable = readable;
            feature.writable = readable and genapi::writable(*access);
        }

        void refresh_all()
        {
            settings_.invalidate();
            for (auto& feature : features_)
            {
                refresh(feature);
            }
            refresh_balance();
            // SFNC depth is raw * Scan3dCoordinateScale + Scan3dCoordinateOffset in Scan3dDistanceUnit (default mm).
            // Pixel denotes disparity.
            metres_per_unit_ = 0.0;
            metres_offset_ = 0.0;
            auto* scale = features().get<genapi::Float>("Scan3dCoordinateScale");
            auto* offset = features().get<genapi::Float>("Scan3dCoordinateOffset");
            auto* unit = features().get<genapi::Enumeration>("Scan3dDistanceUnit");
            result<std::string_view> unit_name = std::string_view{"Millimeter"};
            if (unit != nullptr)
            {
                unit_name = unit->get();
            }
            double metres = 0.0;
            if (unit_name == "Millimeter")
            {
                metres = 0.001;
            }
            else if (unit_name == "Meter")
            {
                metres = 1.0;
            }
            else if (unit_name == "Inch")
            {
                metres = 0.0254;
            }
            if (scale != nullptr)
            {
                metres_per_unit_ = scale->get().value_or(0.0) * metres;
            }
            if (offset != nullptr)
            {
                metres_offset_ = offset->get().value_or(0.0) * metres;
            }
        }

        void adjust_exposure(Frame const& frame)
        {
            if (not auto_exposure_ or not exposure_->writable or not exposure_auto_.settling.measure_frame())
            {
                return;
            }
            exposure_auto_.target = LINEAR_TARGET;
            if (auto format = processing::format_of(frame.pixel_format); format and viewer::gamma_encoded(format->layout))
            {
                exposure_auto_.target = ENCODED_TARGET;
            }
            auto level = viewer::exposure_level(frame, HIGHLIGHTS, exposure_auto_.target);
            if (not level)
            {
                return;
            }
            auto stepped = step_exposure(features(), exposure_auto_, *level, UNBOUNDED);
            if (not stepped)
            {
                log_.error(std::format("KickCam auto exposure: {}", stepped.error().message()));
                return;
            }
            if (*stepped)
            {
                refresh(*exposure_);
                refresh(*gain_);
                std::string text = std::format("KickCam auto exposure: ExposureTime = {}", exposure_->real);
                if (gain_->readable)
                {
                    text += std::format(", Gain = {}", gain_->real);
                }
                log_.info(std::move(text), "KickCam auto exposure");
            }
        }

        void adjust_tone(Frame const& frame)
        {
            processing::Statistics statistics;
            if (not processing::accumulate(frame, 0.0f, 1.0f, 0, frame.height, statistics))
            {
                return;
            }
            processing::Tone const current{display_.black_level(), display_.white_level(), display_.gamma()};
            auto tone = tone_auto_.next(statistics, current);
            if (not tone)
            {
                return;
            }
            display_.set_black_level(tone->black);
            display_.set_white_level(tone->white);
            display_.set_gamma(tone->gamma);
        }

        void refresh_balance()
        {
            for (Colour colour : COLOURS)
            {
                balance_[channel(colour)] = read_balance(features(), colour);
            }
            if (not balance_reference_ and std::ranges::all_of(balance_, [](auto const& gain) { return gain.has_value(); }))
            {
                balance_reference_ = std::array{balance_[0]->value, balance_[1]->value, balance_[2]->value};
            }
        }

        // Starts from the gains read at open, without the damping of earlier runs: one scene gives one balance.
        void balance_once()
        {
            if (balance_reference_)
            {
                for (Colour colour : COLOURS)
                {
                    if (auto written = write_balance(features(), colour, (*balance_reference_)[channel(colour)]); not written)
                    {
                        log_.error(std::format("white balance: {}", written.error().message()));
                    }
                }
                refresh_balance();
            }
            balance_auto_.damping = {};
            balance_auto_.settling.start();
            balance_steps_ = BALANCE_STEPS;
        }

        bool white_balance_adjustable() const
        {
            auto const& red = balance_[channel(Colour::red)];
            auto const& blue = balance_[channel(Colour::blue)];
            return red and red->writable and blue and blue->writable;
        }

        processing::Region reference(uint32_t width, uint32_t height) const
        {
            if (reference_)
            {
                return *reference_;
            }
            return {(width - std::min(width, REFERENCE_SIZE)) / 2, (height - std::min(height, REFERENCE_SIZE)) / 2, REFERENCE_SIZE,
                    REFERENCE_SIZE};
        }

        void adjust_white_balance(Frame const& frame)
        {
            bool const once = balance_steps_ > 0;
            processing::Region region{0, 0, frame.width, frame.height};
            if (once)
            {
                region = reference(frame.width, frame.height);
            }
            if ((not auto_white_balance_ and not once) or not white_balance_adjustable() or not balance_auto_.settling.measure_frame())
            {
                return;
            }
            processing::Statistics statistics;
            auto measured = processing::crop(frame, region).and_then([&](Frame const& patch)
            {
                return processing::accumulate(patch, 0.0f, 1.0f, 0, patch.height, statistics);
            });
            auto gains = measured.and_then([&] { return processing::grey_world(statistics, {1.0f, 1.0f, 1.0f}, balance_auto_.zones); });
            if (not gains)
            {
                balance_steps_ = 0;
                return;
            }
            auto stepped = step_white_balance(features(), balance_auto_, *gains);
            if (not stepped)
            {
                log_.error(std::format("KickCam white balance: {}", stepped.error().message()));
            }
            if (once)
            {
                --balance_steps_;
            }
            if (stepped and not *stepped)
            {
                balance_steps_ = 0;
                return;
            }
            refresh_balance();
            if (stepped)
            {
                std::string text = "KickCam white balance:";
                for (Colour colour : COLOURS)
                {
                    if (balance_[channel(colour)])
                    {
                        text += std::format(" {} = {}", COLOUR_NAMES[channel(colour)], balance_[channel(colour)]->value);
                    }
                }
                log_.info(std::move(text), "KickCam white balance");
            }
        }

        static double returned(StreamStatus const& status)
        {
            return static_cast<double>(status.frames_complete + status.frames_missing_packets + status.frames_too_large
                                       + status.frames_aborted);
        }

        void report_frame_errors()
        {
            std::array const lost{
                std::pair{to_string(FrameStatus::missing_packets), status_.frames_missing_packets - second_from_.frames_missing_packets},
                std::pair{to_string(FrameStatus::too_large), status_.frames_too_large - second_from_.frames_too_large},
                std::pair{to_string(FrameStatus::aborted), status_.frames_aborted - second_from_.frames_aborted},
                std::pair{"dropped", status_.frames_dropped - second_from_.frames_dropped},
                std::pair{"missed", status_.frames_missed - second_from_.frames_missed},
            };
            for (auto const& [name, count] : lost)
            {
                if (count != 0)
                {
                    log_.error(std::format("{} frames {} in the last second", count, name), name);
                }
            }
        }

        int64_t on_grid(Feature const& feature, int64_t value) const
        {
            int64_t const inc = feature.integer_inc;
            int64_t const clamped = std::clamp(value, feature.integer_min, feature.integer_max);
            int64_t snapped = feature.integer_min + (clamped - feature.integer_min + inc / 2) / inc * inc;
            if (snapped > feature.integer_max)
            {
                snapped -= inc;
            }
            return snapped;
        }

        void draw(Feature& feature)
        {
            if (feature.node == nullptr)
            {
                return;
            }
            char const* name = feature.node->name().c_str();
            if (not feature.readable)
            {
                ImGui::TextDisabled("%s: not available", name);
                return;
            }

            bool const automatic = (&feature == exposure_ or &feature == gain_) and auto_exposure_;
            ImGui::BeginDisabled(not feature.writable or automatic or (feature.shapes_payload and locked()));
            bool changed_others = false;
            if (auto* real = dynamic_cast<genapi::Float*>(feature.node))
            {
                ImGuiSliderFlags flags = ImGuiSliderFlags_None;
                if (feature.real_min > 0.0 and feature.real_max > 100.0 * feature.real_min)
                {
                    flags = ImGuiSliderFlags_Logarithmic;
                }
                // SFNC gives ExposureTime in microseconds.
                double scale = 1.0;
                char const* format = "%.2f";
                if (&feature == exposure_)
                {
                    scale = 1000.0;
                    format = "%.2f ms";
                }
                double value = feature.real / scale;
                double min = feature.real_min / scale;
                double max = feature.real_max / scale;
                if (ImGui::SliderScalar(name, ImGuiDataType_Double, &value, &min, &max, format, flags))
                {
                    report(*real, value * scale, real->set(value * scale));
                    refresh(feature);
                }
                changed_others = ImGui::IsItemDeactivatedAfterEdit();
            }
            else if (auto* integer = dynamic_cast<genapi::Integer*>(feature.node))
            {
                int64_t value = feature.integer;
                bool edited = false;
                if (feature.shapes_payload)
                {
                    edited = ImGui::InputScalar(name, ImGuiDataType_S64, &value, &feature.integer_inc, nullptr, nullptr,
                                                ImGuiInputTextFlags_EnterReturnsTrue);
                    changed_others = edited;
                }
                else
                {
                    edited = ImGui::SliderScalar(name, ImGuiDataType_S64, &value, &feature.integer_min, &feature.integer_max);
                    changed_others = ImGui::IsItemDeactivatedAfterEdit();
                }
                if (edited)
                {
                    int64_t const snapped = on_grid(feature, value);
                    report(*integer, snapped, integer->set(snapped));
                    refresh(feature);
                }
            }
            else if (auto* boolean = dynamic_cast<genapi::Boolean*>(feature.node))
            {
                bool value = feature.boolean;
                if (ImGui::Checkbox(name, &value))
                {
                    report(*boolean, value, boolean->set(value));
                    changed_others = true;
                }
            }
            else if (auto* enumeration = dynamic_cast<genapi::Enumeration*>(feature.node))
            {
                if (ImGui::BeginCombo(name, viewer::spaced(feature.entry).c_str()))
                {
                    for (std::string const& entry : feature.entries)
                    {
                        if (ImGui::Selectable(viewer::spaced(entry).c_str(), entry == feature.entry))
                        {
                            report(*enumeration, entry, enumeration->set(entry));
                            changed_others = true;
                        }
                    }
                    ImGui::EndCombo();
                }
            }
            ImGui::EndDisabled();
            if (changed_others)
            {
                refresh_all();
            }
        }

        // Earlier writes may have changed the feature's limits.
        void write(Feature& feature, int64_t value)
        {
            refresh(feature);
            auto* node = dynamic_cast<genapi::Integer*>(feature.node);
            if (node == nullptr or not feature.writable)
            {
                return;
            }
            int64_t const snapped = on_grid(feature, value);
            report(*node, snapped, node->set(snapped));
        }

        // Even crop offsets preserve the reported Bayer pattern.
        void set_resolution(Resolution resolution, Resolution sensor)
        {
            Feature& offset_x = *find("OffsetX");
            Feature& offset_y = *find("OffsetY");
            write(offset_x, 0);
            write(offset_y, 0);
            write(*find("Width"), resolution.width);
            write(*find("Height"), resolution.height);
            write(offset_x, (sensor.width - resolution.width) / 4 * 2);
            write(offset_y, (sensor.height - resolution.height) / 4 * 2);
            refresh_all();
        }

        void draw_resolution()
        {
            Feature const& width = *find("Width");
            Feature const& height = *find("Height");
            if (not width.readable or not height.readable)
            {
                return;
            }
            Resolution sensor{width.integer_max, height.integer_max};
            Feature const& width_max = *find("WidthMax");
            Feature const& height_max = *find("HeightMax");
            if (width_max.readable and height_max.readable)
            {
                sensor = {width_max.integer, height_max.integer};
            }

            ImGui::BeginDisabled(not width.writable or not height.writable or locked());
            std::string const current = std::format("{} x {}", width.integer, height.integer);
            if (ImGui::BeginCombo("Resolution", current.c_str()))
            {
                std::optional<Resolution> chosen;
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
                if (chosen)
                {
                    set_resolution(*chosen, sensor);
                }
            }
            ImGui::EndDisabled();
        }

        void draw_balance()
        {
            for (Colour colour : COLOURS)
            {
                result<Reading>& cached = balance_[channel(colour)];
                if (not cached)
                {
                    continue;
                }
                Reading gain = *cached;
                char const* name = COLOUR_NAMES[channel(colour)];
                bool const automatic = auto_white_balance_ or balance_steps_ > 0;
                ImGui::BeginDisabled(not gain.writable or automatic);
                if (ImGui::SliderScalar(std::format("{}##balance", name).c_str(), ImGuiDataType_Double, &gain.value, &gain.min,
                                        &gain.max, "%.4g"))
                {
                    auto written = write_balance(features(), colour, gain.value);
                    if (written)
                    {
                        log_.info(std::format("{} balance = {}", name, gain.value), name);
                    }
                    else
                    {
                        log_.error(std::format("{} balance = {}: {}", name, gain.value, written.error().message()), name);
                    }
                    cached = read_balance(features(), colour);
                }
                ImGui::EndDisabled();
            }
        }

        void draw_controls()
        {
            ImGui::TextUnformatted(name_.c_str());
            ImGui::TextUnformatted(detail_.c_str());
            if (ImGui::Button("Close"))
            {
                next_ = Next::close;
            }

            ImGui::SeparatorText("Acquisition");
            gev::Device* device = gev_device();
            ImGui::BeginDisabled((device != nullptr and not device->has_control()) or (changing_ and not acquiring_));
            if (acquiring_)
            {
                if (ImGui::Button("Stop"))
                {
                    stop();
                }
            }
            else if (ImGui::Button("Start"))
            {
                start();
            }
            ImGui::EndDisabled();
            ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.55f);
            draw(*find("AcquisitionFrameRateEnable"));
            draw(*find("AcquisitionFrameRate"));

            ImGui::SeparatorText("Image format");
            if (locked())
            {
                ImGui::TextDisabled("stop the acquisition to change the format or size");
            }
            for (char const* name : {"PixelFormat", "BinningHorizontal", "BinningVertical", "BinningHorizontalMode", "BinningVerticalMode"})
            {
                draw(*find(name));
            }
            Feature& frame_size = *find("FrameSize");
            if (frame_size.node != nullptr)
            {
                draw(frame_size);
            }
            else
            {
                draw_resolution();
            }
            draw(*find("ReverseX"));
            draw(*find("ReverseY"));

            Feature& exposure_auto = *find("ExposureAuto");
            Feature& gain_auto = *find("GainAuto");
            Feature& gain = *find("Gain");
            Feature& gamma = *find("Gamma");
            if (exposure_auto.node != nullptr or exposure_->node != nullptr or gain_auto.node != nullptr or gain.node != nullptr
                or gamma.node != nullptr)
            {
                ImGui::SeparatorText("Exposure");
                draw(exposure_auto);
                draw(*exposure_);
                if (exposure_->readable)
                {
                    ImGui::SameLine();
                    ImGui::BeginDisabled(not exposure_->writable);
                    if (ImGui::Checkbox("KickCam auto", &auto_exposure_) and auto_exposure_)
                    {
                        exposure_auto_.damping = {};
                    }
                    ImGui::EndDisabled();
                    char const* tooltip = "KickCam measures the frames and writes ExposureTime, then Gain.\n"
                                          "ExposureAuto is the camera's own algorithm.";
                    if (not exposure_->writable)
                    {
                        tooltip = "ExposureTime is read-only now: the camera locks it, for instance while acquiring.";
                    }
                    ImGui::SetItemTooltip("%s", tooltip);
                }
                draw(gain_auto);
                draw(gain);
                draw(gamma);
            }

            Feature& balance_auto = *find("BalanceWhiteAuto");
            if (balance_auto.node != nullptr or balance_[0] or balance_[1] or balance_[2])
            {
                ImGui::SeparatorText("White balance");
                draw(balance_auto);
                bool const adjustable = white_balance_adjustable();
                ImGui::BeginDisabled(not adjustable);
                if (ImGui::Button("KickCam balance once"))
                {
                    balance_once();
                }
                ImGui::SetItemTooltip("KickCam restores the gains read when the camera opened, then measures the reference area\n"
                                      "and writes the red and blue gains until they settle: one scene gives one balance.\n"
                                      "BalanceWhiteAuto is the camera's own algorithm.");
                ImGui::SameLine();
                if (ImGui::Checkbox("KickCam continuous", &auto_white_balance_) and auto_white_balance_)
                {
                    balance_auto_.damping = {};
                }
                ImGui::SetItemTooltip("KickCam keeps measuring the frames and writing the red and blue gains, from the current ones.\n"
                                      "BalanceWhiteAuto is the camera's own algorithm.");
                ImGui::EndDisabled();
                if (adjustable)
                {
                    ImGui::TextDisabled("reference: click a neutral area of the image");
                }
                else if (balance_[channel(Colour::red)] and balance_[channel(Colour::blue)])
                {
                    ImGui::TextDisabled("red and blue gains are read-only");
                }
                else
                {
                    ImGui::TextDisabled("camera has no RGB gains: use its BalanceWhiteAuto");
                }
                draw_balance();
            }

            processing::Layout layout = processing::Layout::mono;
            if (last_frame_)
            {
                auto format = processing::format_of(last_frame_->pixel_format);
                if (format)
                {
                    layout = format->layout;
                }
            }

            ImGui::SeparatorText("Colour calibration");
            ImGui::BeginDisabled(layout != processing::Layout::bayer or calibration_.running());
            if (ImGui::Button("Calibrate with a ColorChecker"))
            {
                calibration_.start(display_.settings());
            }
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("KickCam finds a 24-patch ColorChecker over 8 frames, then fits the display's gains and colour\n"
                                  "matrix. Bayer frames only: the display applies gains and a matrix to them alone.");
            ImGui::SameLine();
            if (ImGui::Button("Reset colour"))
            {
                display_.set_colour({1.0f, 1.0f, 1.0f}, processing::IDENTITY, {});
            }
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("%s", calibration_.status().c_str());
            ImGui::PopTextWrapPos();

            ImGui::SeparatorText("Display");
            bool mirror_x = display_.mirror_x();
            bool mirror_y = display_.mirror_y();
            bool const mirrored = ImGui::Checkbox("mirror left-right", &mirror_x);
            ImGui::SameLine();
            if (ImGui::Checkbox("mirror top-bottom", &mirror_y) or mirrored)
            {
                display_.set_mirror(mirror_x, mirror_y);
            }
            ImGui::SetItemTooltip("Mirrors the image on this display only, for a camera whose ReverseX or ReverseY does nothing.");
            processing::Interpolation const interpolation = display_.detail().interpolation;
            bool const ycbcr422 = layout == processing::Layout::bayer
                                  and (interpolation == processing::Interpolation::directional
                                       or interpolation == processing::Interpolation::malvar_quad);
            if (layout == processing::Layout::depth)
            {
                draw_depth_range();
            }
            else
            {
                bool srgb = display_.srgb();
                if (not viewer::gamma_encoded(layout))
                {
                    ImGui::BeginDisabled(ycbcr422);
                    if (ImGui::Checkbox("sRGB gamma", &srgb))
                    {
                        display_.set_srgb(srgb);
                    }
                    ImGui::EndDisabled();
                    if (ycbcr422)
                    {
                        ImGui::SetItemTooltip("%s", UNUSED_BY_422);
                    }
                }
                ImGui::Checkbox("auto levels", &auto_tone_);
                ImGui::SetItemTooltip("KickCam sets the black and white levels from the darkest and brightest samples,\n"
                                      "and the gamma that brings the mean to mid-grey. Display only: the camera is unchanged.");
                ImGui::BeginDisabled(auto_tone_);
                float black_level = display_.black_level();
                if (ImGui::SliderFloat("black level", &black_level, 0.0f, 0.25f, "%.3f"))
                {
                    display_.set_black_level(black_level);
                }
                float white_level = display_.white_level();
                if (ImGui::SliderFloat("white level", &white_level, 0.5f, 1.0f, "%.3f"))
                {
                    display_.set_white_level(white_level);
                }
                ImGui::BeginDisabled(ycbcr422);
                float gamma = display_.gamma();
                if (ImGui::SliderFloat("gamma", &gamma, processing::GAMMA_MIN, processing::GAMMA_MAX, "%.2f"))
                {
                    display_.set_gamma(gamma);
                }
                ImGui::EndDisabled();
                if (ycbcr422)
                {
                    ImGui::SetItemTooltip("%s", UNUSED_BY_422);
                }
                ImGui::EndDisabled();
            }
            if (layout == processing::Layout::bayer)
            {
                processing::Detail detail = display_.detail();
                int interpolation = static_cast<int>(detail.interpolation);
                if (ImGui::Combo("demosaic", &interpolation, "bilinear\0Malvar-He-Cutler\0GBTF\0MLRI\0directional 4:2:2\0Malvar 4:2:2\0"))
                {
                    detail.interpolation = static_cast<processing::Interpolation>(interpolation);
                    display_.set_detail(detail);
                }
                ImGui::SetItemTooltip("directional 4:2:2 and Malvar 4:2:2: Vulkan only, BayerRG12p or BayerBG12p. They convert to\n"
                                      "BT.601 4:2:2 through the sRGB curve, without gamma or false colour filter.");
                ImGui::BeginDisabled(ycbcr422);
                int false_colour = static_cast<int>(detail.false_colour);
                if (ImGui::Combo("false colour", &false_colour, "none\0median\0guided\0"))
                {
                    detail.false_colour = static_cast<processing::FalseColour>(false_colour);
                    display_.set_detail(detail);
                }
                if (ycbcr422)
                {
                    ImGui::SetItemTooltip("%s", UNUSED_BY_422);
                }
                if (detail.false_colour == processing::FalseColour::guided)
                {
                    int window = static_cast<int>(detail.guided_window);
                    if (ImGui::Combo("guided window", &window, "5 x 5\0" "3 x 3\0"))
                    {
                        detail.guided_window = static_cast<processing::GuidedWindow>(window);
                        display_.set_detail(detail);
                    }
                }
                if (detail.false_colour == processing::FalseColour::median)
                {
                    int passes = detail.median_passes;
                    if (ImGui::SliderInt("median passes", &passes, 1, processing::MAX_MEDIAN_PASSES))
                    {
                        detail.median_passes = static_cast<uint8_t>(passes);
                        display_.set_detail(detail);
                    }
                }
                ImGui::EndDisabled();
            }

            ImGui::SeparatorText("Stream");
            if (device != nullptr)
            {
                ImGui::InputInt("packet size", &wanted_packet_size_, 4, 512);
                ImGui::SameLine();
                if (ImGui::Button("Apply"))
                {
                    launch_.options.gev_stream.packet_size = static_cast<uint16_t>(std::clamp(wanted_packet_size_, 576, 65535));
                    launch_.start = acquiring_;
                    next_ = Next::reopen;
                }
            }
            ImGui::PopItemWidth();

            if (std::string const& error = log_.latest_error(); not error.empty())
            {
                ImGui::Separator();
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", error.c_str());
                ImGui::PopTextWrapPos();
            }
        }

        void draw_statistics()
        {
            ImGui::SeparatorText("Stream");
            ImGui::Text("%.1f fps", fps_);
            if (last_frame_)
            {
                ImGui::Text("%ux%u, pixel format 0x%08X", last_frame_->width, last_frame_->height, last_frame_->pixel_format);
                ImGui::Text("block %llu", static_cast<unsigned long long>(last_frame_->block_id));
            }
            if (gev_device() != nullptr)
            {
                if (Stream* stream = camera_->stream())
                {
                    ImGui::Text("stream packets: %u bytes", stream->status().packet_size);
                }
            }
            std::array const counters{
                std::pair{to_string(FrameStatus::complete), status_.frames_complete - counted_from_.frames_complete},
                std::pair{to_string(FrameStatus::missing_packets), status_.frames_missing_packets - counted_from_.frames_missing_packets},
                std::pair{to_string(FrameStatus::too_large), status_.frames_too_large - counted_from_.frames_too_large},
                std::pair{to_string(FrameStatus::aborted), status_.frames_aborted - counted_from_.frames_aborted},
                std::pair{"dropped", status_.frames_dropped - counted_from_.frames_dropped},
                std::pair{"missed", status_.frames_missed - counted_from_.frames_missed},
            };
            for (auto const& [name, count] : counters)
            {
                ImGui::Text("%-16s %llu", name, static_cast<unsigned long long>(count));
            }
            if (ImGui::Button("Reset counters"))
            {
                counted_from_ = status_;
            }
            if (not health_.empty())
            {
                ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "last second: %s", health_.c_str());
            }
            draw_conversion();
        }

        void draw_conversion()
        {
            ImGui::SeparatorText("Conversion");
            switch (display_.path())
            {
                case viewer::Display::Path::none:
                {
                    ImGui::TextDisabled("no frame yet");
                    return;
                }
                case viewer::Display::Path::shader:
                {
                    ImGui::TextUnformatted("uploaded as it is, the OpenGL shader converts it");
                    return;
                }
                case viewer::Display::Path::jpeg:
                {
                    ImGui::TextUnformatted("JPEG: CPU path, decoded then uploaded");
                    return;
                }
                case viewer::Display::Path::widened:
                {
                    ImGui::TextUnformatted("packed samples: CPU path, widened then uploaded");
                    return;
                }
                case viewer::Display::Path::selector:
                {
                    break;
                }
            }

            ImGui::TextUnformatted(converter_.c_str());
            bool const cpu = converter_ == "CPU";
            processing::Detail const detail = display_.detail();
            std::string interpolation = INTERPOLATION_NAMES[static_cast<std::size_t>(detail.interpolation)];
            if (detail.interpolation == processing::Interpolation::bilinear and not cpu)
            {
                interpolation += " (Vulkan runs Malvar-He-Cutler)";
            }
            ImGui::Text("demosaic: %s", interpolation.c_str());
            if (detail.false_colour == processing::FalseColour::median)
            {
                ImGui::Text("false colour: median, %d passes", detail.median_passes);
            }
            else if (detail.false_colour == processing::FalseColour::guided)
            {
                char const* window = "5 x 5";
                if (detail.guided_window == processing::GuidedWindow::three)
                {
                    window = "3 x 3";
                }
                ImGui::Text("false colour: guided, %s window", window);
            }
            else
            {
                ImGui::TextUnformatted("false colour: none");
            }

            viewer::Display::Timing const& timing = display_.timing();
            if (timing.frames == 0)
            {
                ImGui::TextDisabled("timing after one second");
                return;
            }
            processing::Completion const& completion = display_.completion();
            char const* input = "-";
            char const* output = "-";
            if (not cpu)
            {
                input = placement(completion.source_pinned);
                output = placement(completion.target_pinned);
            }
            ImGui::BeginDisabled(cpu);
            ImGui::Text("input:  %s", input);
            ImGui::SetItemTooltip("in place: the GPU reads the camera's frame buffer directly (pinned).\n"
                                  "copied: the frame is first copied into memory the GPU reads (upload).");
            ImGui::Text("output: %s", output);
            ImGui::SetItemTooltip("in place: the GPU writes the image where the viewer reads it (pinned).\n"
                                  "copied: the image is copied out of GPU memory afterwards (readback).");
            ImGui::EndDisabled();
            if (ImGui::BeginTable("timing", 4, ImGuiTableFlags_SizingFixedFit))
            {
                ImGui::TableSetupColumn("ms");
                ImGui::TableSetupColumn("mean");
                ImGui::TableSetupColumn("min");
                ImGui::TableSetupColumn("max");
                ImGui::TableHeadersRow();
                auto row = [](char const* name, char const* tooltip, viewer::Display::Spread const& spread, bool used)
                {
                    auto ms = [](nanoseconds time) { return std::chrono::duration<double, std::milli>(time).count(); };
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
                            ImGui::Text("%.3f", ms(time));
                        }
                        else
                        {
                            ImGui::TextUnformatted("-");
                        }
                    }
                    ImGui::EndDisabled();
                };
                row("upload", "Host time copying the frame into memory the GPU reads.\n0 when the input is in place.",
                    timing.upload, not cpu);
                row("dispatch", "GPU time of the conversion shaders, from the device's timestamps.\n"
                                "Includes greens and filter.",
                                timing.dispatch, not cpu);
                row("  greens", "MLRI's first pass, which interpolates green. Part of dispatch.", timing.greens,
                    not cpu and timing.greens.max > 0ns);
                row("  filter", "The false colour filter's own pass after GBTF or MLRI. Part of dispatch.", timing.filter,
                    not cpu and timing.filter.max > 0ns);
                row("readback", "Host time copying the image out of GPU memory.\n0 when the output is in place.",
                    timing.readback, not cpu);
                row("total",
                    "Host wall time from submit to the end of wait: upload, dispatch, readback and driver overhead.\n"
                    "On the CPU converter, the whole conversion.",
                    timing.host, true);
                ImGui::EndTable();
            }
            if (fps_ > 0.0)
            {
                ImGui::Text("between frames %.3f ms (%.1f fps)", 1000.0 / fps_, fps_);
                ImGui::SetItemTooltip("Mean time between frames shown, over the last second.\n"
                                      "A total above it means the conversion cannot keep up with the camera.");
            }
            ImGui::TextDisabled("over the last %d frames; total is submit and wait on the host", timing.frames);
        }

        void draw_depth_range()
        {
            float unit = 1.0f;
            float offset = 0.0f;
            char const* format = "%.0f";
            if (metres_per_unit_ > 0.0)
            {
                unit = static_cast<float>(metres_per_unit_);
                offset = static_cast<float>(metres_offset_);
                format = "%.3f m";
            }
            float near = display_.depth_near() * unit + offset;
            float far = display_.depth_far() * unit + offset;
            if (ImGui::DragFloatRange2("depth range", &near, &far, 10.0f * unit, offset, 65535.0f * unit + offset, format, format,
                                       ImGuiSliderFlags_AlwaysClamp))
            {
                display_.set_depth_range((near - offset) / unit, (far - offset) / unit);
            }
        }

        void draw_image()
        {
            float const width = static_cast<float>(display_.width());
            float const height = static_cast<float>(display_.height());
            if (width == 0.0f)
            {
                return;
            }
            ImVec2 const room = ImGui::GetContentRegionAvail();
            float const fit = std::min(room.x / width, room.y / height);
            ImVec2 const size(width * fit, height * fit);
            float span = 1.0f / zoom_; // share of the image across the view
            centre_.x = std::clamp(centre_.x, span / 2.0f, 1.0f - span / 2.0f);
            centre_.y = std::clamp(centre_.y, span / 2.0f, 1.0f - span / 2.0f);
            ImVec2 const uv0(centre_.x - span / 2.0f, centre_.y - span / 2.0f);
            ImGui::Image(static_cast<ImTextureID>(display_.texture()), size, uv0, ImVec2(uv0.x + span, uv0.y + span));
            ImVec2 const origin = ImGui::GetItemRectMin();
            // Image coordinates, from 0 to 1, under a screen position.
            auto image_at = [&](ImVec2 screen)
            {
                return ImVec2(uv0.x + (screen.x - origin.x) / size.x * span, uv0.y + (screen.y - origin.y) / size.y * span);
            };

            if (ImGui::IsItemHovered())
            {
                ImGuiIO const& io = ImGui::GetIO();
                if (io.MouseWheel != 0.0f)
                {
                    ImVec2 const fixed = image_at(io.MousePos);
                    zoom_ = std::clamp(zoom_ * std::pow(1.25f, io.MouseWheel), 1.0f, 32.0f);
                    float const next = 1.0f / zoom_;
                    centre_.x = fixed.x - (io.MousePos.x - origin.x) / size.x * next + next / 2.0f;
                    centre_.y = fixed.y - (io.MousePos.y - origin.y) / size.y * next + next / 2.0f;
                }
                if (ImGui::IsMouseDragging(ImGuiMouseButton_Right))
                {
                    centre_.x -= io.MouseDelta.x / size.x * span;
                    centre_.y -= io.MouseDelta.y / size.y * span;
                }
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Right))
                {
                    zoom_ = 1.0f;
                    centre_ = ImVec2(0.5f, 0.5f);
                }
            }
            ImDrawList* drawing = ImGui::GetWindowDrawList();
            if (zoom_ > 1.0f)
            {
                std::string const label = std::format("x{:.1f}", zoom_);
                drawing->AddText(ImVec2(origin.x + 8.0f, origin.y + 8.0f), IM_COL32(255, 255, 255, 220), label.c_str());
            }
            // The screen position of a point of the frame, in pixels.
            auto screen_of = [&](double x, double y)
            {
                if (display_.mirror_x())
                {
                    x = width - x;
                }
                if (display_.mirror_y())
                {
                    y = height - y;
                }
                return ImVec2(origin.x + (static_cast<float>(x) / width - uv0.x) / span * size.x,
                              origin.y + (static_cast<float>(y) / height - uv0.y) / span * size.y);
            };
            drawing->PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);
            if (calibration_.running() and calibration_.corners())
            {
                processing::Corners const& corners = *calibration_.corners();
                double const half = std::hypot(corners[1].x - corners[0].x, corners[1].y - corners[0].y) / 5.0 / 4.0;
                for (processing::Point const& centre : processing::patch_centres(corners))
                {
                    drawing->AddRect(screen_of(centre.x - half, centre.y - half), screen_of(centre.x + half, centre.y + half),
                                     IM_COL32(0, 255, 0, 220));
                }
            }
            drawing->PopClipRect();
            if (not white_balance_adjustable())
            {
                return;
            }

            uint32_t const image_width = display_.width();
            uint32_t const image_height = display_.height();
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left) and image_width >= REFERENCE_SIZE and image_height >= REFERENCE_SIZE)
            {
                ImVec2 at = image_at(ImGui::GetMousePos());
                if (display_.mirror_x())
                {
                    at.x = 1.0f - at.x;
                }
                if (display_.mirror_y())
                {
                    at.y = 1.0f - at.y;
                }
                int64_t const x = static_cast<int64_t>(at.x * width) - REFERENCE_SIZE / 2;
                int64_t const y = static_cast<int64_t>(at.y * height) - REFERENCE_SIZE / 2;
                reference_ = processing::Region{static_cast<uint32_t>(std::clamp<int64_t>(x, 0, image_width - REFERENCE_SIZE)),
                                                static_cast<uint32_t>(std::clamp<int64_t>(y, 0, image_height - REFERENCE_SIZE)),
                                                REFERENCE_SIZE, REFERENCE_SIZE};
            }
            processing::Region const patch = reference(image_width, image_height);
            drawing->PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);
            drawing->AddRect(screen_of(patch.x, patch.y), screen_of(patch.x + patch.width, patch.y + patch.height),
                             IM_COL32(255, 255, 255, 200));
            drawing->PopClipRect();
        }

        Launch launch_;
        std::string model_;
        std::string name_;
        std::string detail_;
        std::vector<FrameBuffer> buffers_; // before camera_: its stream writes here until it is destroyed
        std::unique_ptr<AnyCamera> camera_;
        viewer::Display& display_;
        viewer::Log& log_;
        std::string converter_; // the name last logged

        std::array<Feature, FEATURES.size()> features_;
        Feature* exposure_{nullptr};
        Feature* gain_{nullptr};
        bool auto_exposure_{false};
        processing::AutoExposure exposure_auto_;
        bool auto_white_balance_{false};
        processing::AutoWhiteBalance balance_auto_;
        int balance_steps_{0};
        std::optional<std::array<double, 3>> balance_reference_; // red, green and blue gains at the first read
        viewer::Calibration calibration_;
        bool auto_tone_{false};
        processing::AutoTone tone_auto_;
        float zoom_{1.0f};
        ImVec2 centre_{0.5f, 0.5f}; // of the view, in image coordinates from 0 to 1
        std::optional<processing::Region> reference_;
        std::array<result<Reading>, 3> balance_; // red, green, blue
        int wanted_packet_size_;
        bool acquiring_{false}; // started or starting
        bool changing_{false};  // a start or stop under way
        bool reload_{false};    // a stop under way to load the parameter file, then start again
        Next next_{Next::stay};
        std::size_t payload_size_{0};

        StreamStatus status_{};       // kept once the stream stops
        StreamStatus counted_from_{}; // set by Reset counters
        StreamStatus second_from_{};  // at fps_since_
        std::string health_;
        std::optional<Frame> last_frame_;
        steady_clock::time_point fps_since_{steady_clock::now()};
        double fps_{0.0};
        bool show_statistics_{true};

        viewer::Settings settings_;
        double metres_per_unit_{0.0}; // 0 when the camera does not give the depth scale
        double metres_offset_{0.0};
    };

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

    result<std::unique_ptr<Viewer>, std::string> open(Launch const& launch, viewer::Display& display, viewer::Log& log)
    {
        auto camera = tools::finish(AnyCamera::open(launch.found.spec, launch.options));
        if (not camera)
        {
            return std::unexpected(std::format("open: {}", camera.error().message()));
        }
        genapi::NodeMap& features = (*camera)->features();
        if (auto reserved = display.reserve(dimension(features, "WidthMax", "Width"), dimension(features, "HeightMax", "Height"));
            not reserved)
        {
            return std::unexpected(reserved.error());
        }
        auto viewer = std::make_unique<Viewer>(launch, std::move(*camera), display, log);
        if (launch.start)
        {
            viewer->start();
        }
        return viewer;
    }
}

int main(int argc, char* argv[])
{
    argparse::ArgumentParser program{"kickcam_viewer", KICKCAM_GIT_DESCRIBE};
    program.add_description("Stream a GigE Vision camera, a UVC or RealSense source, a Player One, a Touptek or a USB3 Vision camera into a window.");
    program.add_argument("device")
    .help("a spec, or a bare identifier: node, port or bus, bus/source, serial number, user-defined name, IP or MAC address, USB3 Vision GUID; "
          "fake: or fake:<directory> for the fake camera; without it, the window lists the cameras found and the fake camera")
    .nargs(argparse::nargs_pattern::optional);
    program.add_argument("--timeout").help("discovery timeout in ms").metavar("MS").default_value(1000).scan<'i', int>();
    program.add_argument("--packet-size").help("largest stream packet size to try, the interface MTU by default").metavar("BYTES").default_value(0).scan<'i', int>();
    program.add_argument("--backend").help("Bayer conversion, vulkan when a device takes it by default").choices("cpu", "vulkan").metavar("cpu|vulkan");
    try
    {
        program.parse_args(argc, argv);
    }
    catch (std::exception const& error)
    {
        std::print(stderr, "{}\n{}", error.what(), program.help().str());
        return 2;
    }

    processing::Backend backend = processing::Backend::automatic;
    if (program.present("--backend") == "cpu")
    {
        backend = processing::Backend::cpu;
    }
    else if (program.present("--backend") == "vulkan")
    {
        backend = processing::Backend::vulkan;
    }
    milliseconds const timeout{program.get<int>("--timeout")};
    CameraOptions options;
    if (int const packet_size = program.get<int>("--packet-size"); packet_size != 0)
    {
        options.gev_stream.packet_size = static_cast<uint16_t>(std::clamp(packet_size, 576, 65535));
    }
    // At one poll per GUI frame, full rate needs about 8 MiB queued. Linux defaults usbfs_memory_mb to 16.
    options.playerone_stream.in_flight = 8 << 20;
    std::optional<Discovered> wanted;
    if (program.present("device"))
    {
        auto found = find(program.get<std::string>("device"), timeout);
        if (not found)
        {
            std::println(stderr, "{}", found.error().message());
            return 1;
        }
        wanted = *found;
    }

    viewer::GuiApp app{"kickcam_viewer", 1280, 800};
    if (not app.valid())
    {
        std::println(stderr, "cannot open a window");
        return 1;
    }
    auto display = viewer::Display::create(app.glsl_version(), backend);
    if (not display)
    {
        std::println(stderr, "display: {}", display.error());
        return 1;
    }
    viewer::Log log;
    std::unique_ptr<Viewer> viewer;
    if (wanted)
    {
        auto opened = open({*wanted, options}, **display, log);
        if (not opened)
        {
            std::println(stderr, "{}", opened.error());
            return 1;
        }
        viewer = std::move(*opened);
    }
    viewer::Picker picker{timeout};
    std::signal(SIGINT, [](int) { interrupted = 1; });
    std::signal(SIGTERM, [](int) { interrupted = 1; });
    while (not interrupted and app.begin_frame())
    {
        std::optional<Launch> launch;
        if (viewer != nullptr)
        {
            viewer->poll();
            Next const next = viewer->draw(app.scale());
            if (next == Next::reopen)
            {
                launch = viewer->launch();
            }
            if (next != Next::stay)
            {
                viewer.reset();
            }
        }
        else if (auto chosen = picker.draw())
        {
            launch = Launch{*chosen, options};
        }
        if (launch)
        {
            auto opened = open(*launch, **display, log);
            if (opened)
            {
                viewer = std::move(*opened);
            }
            else
            {
                log.error(opened.error());
                picker.set_message(opened.error());
            }
        }
        app.end_frame();
    }
    return 0;
}
