#include <argparse/argparse.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <csignal>
#include <format>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "imgui.h"

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/gev/Camera.h"
#include "kickcam/gev/Discovery.h"
#include "kickcam/gev/Network.h"
#include "kickcam/gev/Stream.h"
#include "kickcam/version.h"

#include "Display.h"
#include "GuiApp.h"
#include "Pixels.h"
#include "find_device.h"

using namespace kickcam;

namespace
{
    constexpr int BUFFERS = 8;

    volatile std::sig_atomic_t interrupted = 0;

    char const* status_name(FrameStatus status)
    {
        switch (status)
        {
            case FrameStatus::complete:        { return "complete"; }
            case FrameStatus::missing_packets: { return "missing packets"; }
            case FrameStatus::too_large:       { return "too large"; }
            case FrameStatus::aborted:         { return "aborted"; }
        }
        return "?";
    }

    // Drawn by their type, in the sections of draw_controls. A camera without one of them shows the others.
    constexpr std::array<char const*, 19> FEATURES{"PixelFormat", "BinningHorizontal", "BinningVertical", "BinningHorizontalMode",
                                                   "BinningVerticalMode", "Width", "Height", "OffsetX", "OffsetY",
                                                   "AcquisitionFrameRate", "ExposureTime", "Gain", "RGain", "GGain", "BGain",
                                                   "ReverseX", "ReverseY", "WidthMax", "HeightMax"};

    // The first ones change the payload, which the stream's buffers are sized for: they are written only while the
    // acquisition is stopped.
    constexpr std::size_t PAYLOAD_FEATURES = 9;

    struct Resolution
    {
        int64_t width;
        int64_t height;
    };

    // Offered besides the full sensor, when they fit it.
    constexpr std::array<Resolution, 8> RESOLUTIONS{{
        {1920, 1080}, {1280, 1024}, {1280, 960}, {1280, 720}, {1024, 768}, {800, 600}, {640, 480}, {320, 240},
    }};

    // The white balance reference patch, in image pixels, and the most steps one balance takes.
    constexpr uint32_t REFERENCE_SIZE = 64;
    constexpr int BALANCE_STEPS = 10;

    // Mean sample value the auto exposure aims for, as a fraction of the largest.
    constexpr double EXPOSURE_TARGET = 110.0 / 255.0;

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

    // SFNC white balance: one BalanceRatio per colour, chosen with BalanceRatioSelector.
    struct Ratio
    {
        char const* entry;
        bool readable{false};
        bool writable{false};
        double value{0.0};
        double min{0.0};
        double max{0.0};
    };

    // Feature values are read at start, after a write, and when the acquisition starts or stops, not every frame: each
    // read is a round trip to the camera.
    class Viewer
    {
    public:
        // packet_size is the stream's, 0 when it is the device's own.
        Viewer(gev::Discovered const& found, gev::Camera& camera, std::unique_ptr<gev::Stream> stream, uint16_t packet_size,
               viewer::Display& display)
            : found_{found}
            , camera_{camera}
            , stream_{std::move(stream)}
            , display_{display}
            , packet_size_{packet_size}
            , wanted_packet_size_{packet_size}
        {
            for (std::size_t i = 0; i < FEATURES.size(); ++i)
            {
                features_[i].node = camera.features().get(FEATURES[i]);
                features_[i].shapes_payload = i < PAYLOAD_FEATURES;
            }
            exposure_ = find("ExposureTime");
            red_gain_ = find("RGain");
            blue_gain_ = find("BGain");
            ratio_selector_ = camera.features().get<genapi::Enumeration>("BalanceRatioSelector");
            balance_ratio_ = camera.features().get<genapi::Float>("BalanceRatio");
            refresh_all();
        }

        ~Viewer()
        {
            if (acquiring_)
            {
                execute("AcquisitionStop");
            }
        }

        Viewer(Viewer const&) = delete;
        Viewer& operator=(Viewer const&) = delete;

        void start()
        {
            if (fit_buffers() and execute("AcquisitionStart"))
            {
                acquiring_ = true;
                last_block_.reset();
            }
            refresh_all();
        }

        void stop()
        {
            if (execute("AcquisitionStop"))
            {
                acquiring_ = false;
            }
            refresh_all();
        }

        // Keeps control, and takes the frames finished since the last call, waiting up to 1 ms for each next one.
        void poll()
        {
            auto& device = camera_.device();
            if (device.has_control())
            {
                auto alive = device.heartbeat();
                if (not alive)
                {
                    message_ = std::format("heartbeat: {}", alive.error().message());
                    if (not device.has_control())
                    {
                        acquiring_ = false;
                    }
                }
            }

            auto const now = steady_clock::now();
            if (now - fps_since_ >= 1s)
            {
                fps_ = fps_frames_ / std::chrono::duration<double>(now - fps_since_).count();
                fps_frames_ = 0;
                fps_since_ = now;
            }

            if (stream_ == nullptr)
            {
                return;
            }
            std::optional<Frame> latest;
            while (true)
            {
                auto frame = stream_->wait(0ns);
                if (not frame)
                {
                    if (frame.error() != Errc::timeout)
                    {
                        message_ = std::format("stream: {}", frame.error().message());
                    }
                    break;
                }
                count(*frame);
                if (frame->status != FrameStatus::complete)
                {
                    stream_->queue(frame->buffer);
                    continue;
                }
                if (latest)
                {
                    stream_->queue(latest->buffer);
                }
                latest = *frame;
            }
            if (latest)
            {
                displayable_ = display_.show(*latest);
                adjust_exposure(*latest);
                adjust_white_balance(*latest);
                stream_->queue(latest->buffer);
            }
        }

        void draw(float scale)
        {
            ImGui::BeginChild("controls", ImVec2(380.0f * scale, 0.0f), ImGuiChildFlags_Borders);
            draw_controls();
            ImGui::EndChild();
            ImGui::SameLine();
            ImGui::BeginChild("image");
            draw_image();
            ImGui::EndChild();
        }

    private:
        bool execute(char const* name)
        {
            auto* command = camera_.features().get<genapi::Command>(name);
            if (command == nullptr)
            {
                message_ = std::format("{}: not in the camera's XML", name);
                return false;
            }
            auto done = command->execute();
            if (not done)
            {
                message_ = std::format("{}: {}", name, done.error().message());
                return false;
            }
            return true;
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
                message_ = std::format("{}: {}", node.name(), value.error().message());
                return false;
            }
            into = U{*value};
            return true;
        }

        void report(genapi::Node const& node, result<void> const& written)
        {
            if (not written)
            {
                message_ = std::format("{}: {}", node.name(), written.error().message());
            }
        }

        // Leaves the feature unreadable when its access is NA or NI, when a read fails, or for a type the viewer does
        // not draw.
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
                message_ = std::format("{}: {}", feature.node->name(), access.error().message());
                return;
            }
            if (*access != genapi::Access::RO and *access != genapi::Access::RW)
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
                if (feature.entries.empty())
                {
                    for (genapi::EnumEntry const* entry : enumeration->entries())
                    {
                        auto entry_access = entry->access();
                        if (entry_access and (*entry_access == genapi::Access::RO or *entry_access == genapi::Access::RW))
                        {
                            feature.entries.push_back(entry->name());
                        }
                    }
                }
            }
            feature.readable = readable;
            feature.writable = readable and *access == genapi::Access::RW;
        }

        void refresh_all()
        {
            for (auto& feature : features_)
            {
                refresh(feature);
            }
            for (Ratio& ratio : ratios_)
            {
                refresh(ratio);
            }
        }

        // Scales the exposure towards EXPOSURE_TARGET, at most every 200 ms so the last write shows in the frame.
        void adjust_exposure(Frame const& frame)
        {
            auto const now = steady_clock::now();
            if (not auto_exposure_ or now - exposure_written_ < 200ms)
            {
                return;
            }
            auto* node = dynamic_cast<genapi::Float*>(exposure_->node);
            auto level = viewer::mean_level(frame);
            if (node == nullptr or not exposure_->writable or not level)
            {
                return;
            }
            double const ratio = std::clamp(EXPOSURE_TARGET / *level, 0.25, 4.0);
            // A multiplicative step never leaves 0: some cameras report 0 as their minimum exposure.
            double const base = std::max({exposure_->real, exposure_->real_min, exposure_->real_max / 10000.0});
            double const wanted = std::clamp(base * ratio, exposure_->real_min, exposure_->real_max);
            if (std::abs(wanted - exposure_->real) < 0.05 * exposure_->real)
            {
                return;
            }
            report(*node, node->set(wanted));
            refresh(*exposure_);
            exposure_written_ = now;
        }

        bool select(Ratio const& ratio)
        {
            auto selected = ratio_selector_->set(ratio.entry);
            report(*ratio_selector_, selected);
            return selected.has_value();
        }

        // Leaves the ratio unreadable when the camera has no BalanceRatio, or does not offer this colour.
        void refresh(Ratio& ratio)
        {
            ratio.readable = false;
            ratio.writable = false;
            if (ratio_selector_ == nullptr or balance_ratio_ == nullptr)
            {
                return;
            }
            bool offered = false;
            for (genapi::EnumEntry const* entry : ratio_selector_->entries())
            {
                auto access = entry->access();
                if (entry->name() == ratio.entry and access and (*access == genapi::Access::RO or *access == genapi::Access::RW))
                {
                    offered = true;
                }
            }
            if (not offered or not select(ratio))
            {
                return;
            }
            auto access = balance_ratio_->access();
            if (not access or (*access != genapi::Access::RO and *access != genapi::Access::RW))
            {
                return;
            }
            genapi::Float const& node = *balance_ratio_;
            ratio.readable = read(node, node.get(), ratio.value) and read(node, node.min(), ratio.min) and read(node, node.max(), ratio.max);
            ratio.writable = ratio.readable and *access == genapi::Access::RW;
        }

        void write(Ratio& ratio, double value)
        {
            if (select(ratio))
            {
                report(*balance_ratio_, balance_ratio_->set(value));
            }
            refresh(ratio);
        }

        bool standard_white_balance() const
        {
            return ratios_[0].readable or ratios_[1].readable or ratios_[2].readable;
        }

        bool white_balance_adjustable() const
        {
            if (standard_white_balance())
            {
                return ratios_[0].writable and ratios_[2].writable;
            }
            return red_gain_->writable and blue_gain_->writable;
        }

        // Centred until the user clicks the image.
        viewer::Region reference(uint32_t width, uint32_t height) const
        {
            if (reference_)
            {
                return *reference_;
            }
            return {(width - std::min(width, REFERENCE_SIZE)) / 2, (height - std::min(height, REFERENCE_SIZE)) / 2, REFERENCE_SIZE,
                    REFERENCE_SIZE};
        }

        // Scales the red and blue ratios (SFNC) or gains (RGain, BGain) until red and blue average as much as green:
        // once on the reference patch, which the user knows is neutral, or continuously over the whole image (grey
        // world, wrong when one colour fills the frame). Steps wait for the last write to show in the frame.
        void adjust_white_balance(Frame const& frame)
        {
            auto const now = steady_clock::now();
            bool const once = balance_steps_ > 0;
            milliseconds interval = 500ms;
            viewer::Region region{0, 0, frame.width, frame.height};
            if (once)
            {
                interval = 150ms;
                region = reference(frame.width, frame.height);
            }
            if ((not auto_white_balance_ and not once) or now - white_balance_written_ < interval)
            {
                return;
            }
            auto means = viewer::channel_means(frame, region);
            if (not means)
            {
                balance_steps_ = 0;
                return;
            }
            auto const [red, green, blue] = *means;
            if (red <= 0.0 or blue <= 0.0)
            {
                balance_steps_ = 0;
                return;
            }
            white_balance_written_ = now;
            if (once)
            {
                --balance_steps_;
                if (std::abs(green / red - 1.0) < 0.02 and std::abs(green / blue - 1.0) < 0.02)
                {
                    balance_steps_ = 0;
                    return;
                }
            }
            if (standard_white_balance())
            {
                correct(ratios_[0], green / red);
                correct(ratios_[2], green / blue);
                return;
            }
            correct_gain(*red_gain_, green / red);
            correct_gain(*blue_gain_, green / blue);
        }

        // Half the step, in log terms, as in correct_gain.
        void correct(Ratio& ratio, double wanted)
        {
            if (not ratio.writable or std::abs(wanted - 1.0) < 0.02)
            {
                return;
            }
            write(ratio, std::clamp(ratio.value * std::clamp(std::sqrt(wanted), 0.8, 1.25), ratio.min, ratio.max));
        }

        void correct_gain(Feature& gain, double ratio)
        {
            auto* node = dynamic_cast<genapi::Integer*>(gain.node);
            if (node == nullptr or not gain.writable or std::abs(ratio - 1.0) < 0.02)
            {
                return;
            }
            // The GE134GC's colour gains act about quadratically: half the step, in log terms, keeps the loop stable, and
            // still converges on linear ones.
            double const wanted = static_cast<double>(gain.integer) * std::clamp(std::sqrt(ratio), 0.8, 1.25);
            int64_t const value = std::clamp(static_cast<int64_t>(std::llround(wanted)), gain.integer_min, gain.integer_max);
            if (value == gain.integer)
            {
                return;
            }
            report(*node, node->set(value));
            refresh(gain);
        }

        // The stream negotiates the size, then keeps it to place the payload: the device's GevSCPSPacketSize must not
        // change behind it.
        void apply_packet_size()
        {
            if (stream_ == nullptr)
            {
                return;
            }
            bool const was_acquiring = acquiring_;
            if (was_acquiring)
            {
                stop();
            }
            // Bounded: a camera that ignored AcquisitionStop keeps sending.
            auto const end = steady_clock::now() + 1s;
            while (steady_clock::now() < end)
            {
                auto frame = stream_->wait(150ms);
                if (not frame)
                {
                    break;
                }
                stream_->queue(frame->buffer);
            }
            auto negotiated = stream_->negotiate_packet_size(static_cast<uint16_t>(std::clamp(wanted_packet_size_, 576, 65535)));
            if (negotiated)
            {
                packet_size_ = *negotiated;
            }
            else
            {
                message_ = std::format("packet size: {}", negotiated.error().message());
            }
            wanted_packet_size_ = packet_size_;
            if (was_acquiring)
            {
                start();
            }
        }

        void count(Frame const& frame)
        {
            ++statuses_[static_cast<std::size_t>(frame.status)];
            ++fps_frames_;
            if (last_block_ and frame.block_id > *last_block_ + 1)
            {
                skipped_ += frame.block_id - *last_block_ - 1;
            }
            last_block_ = frame.block_id;
            last_frame_ = frame;
        }

        // Sizes the buffers for PayloadSize. Stream keeps the buffers queued and cannot hand them back: other buffers
        // need another stream, which takes the packet size the device kept.
        bool fit_buffers()
        {
            auto* node = camera_.features().get<genapi::Integer>("PayloadSize");
            if (node == nullptr)
            {
                message_ = "PayloadSize: not in the camera's XML";
                return false;
            }
            auto payload = node->get();
            if (not payload)
            {
                message_ = std::format("PayloadSize: {}", payload.error().message());
                return false;
            }
            std::size_t const size = static_cast<std::size_t>(*payload);
            if (stream_ != nullptr and not buffers_.empty() and buffers_.front().size() == size)
            {
                return true;
            }
            if (stream_ == nullptr or not buffers_.empty())
            {
                stream_.reset();
                auto stream = gev::Stream::open(camera_.device());
                if (not stream)
                {
                    message_ = std::format("stream: {}", stream.error().message());
                    return false;
                }
                stream_ = std::move(*stream);
            }
            buffers_.assign(BUFFERS, std::vector<uint8_t>(size));
            for (auto& buffer : buffers_)
            {
                stream_->queue(buffer);
            }
            return true;
        }

        // The nearest value on the feature's increment grid, within its range.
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

            // A slider writes while it is dragged and reads the other features once released, as their range or
            // access may follow it. A checkbox or a list reads them at once.
            bool const automatic = (&feature == exposure_ and auto_exposure_)
                                   or ((&feature == red_gain_ or &feature == blue_gain_) and auto_white_balance_);
            ImGui::BeginDisabled(not feature.writable or automatic or (feature.shapes_payload and acquiring_));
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
                    report(*real, real->set(value * scale));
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
                    // A typed value is written on Enter only: the size must not follow each keystroke.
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
                    report(*integer, integer->set(on_grid(feature, value)));
                    refresh(feature);
                }
            }
            else if (auto* boolean = dynamic_cast<genapi::Boolean*>(feature.node))
            {
                bool value = feature.boolean;
                if (ImGui::Checkbox(name, &value))
                {
                    report(*boolean, boolean->set(value));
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
                            report(*enumeration, enumeration->set(entry));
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

        // Refreshes the feature first: its limits may follow the features written before it.
        void write(Feature& feature, int64_t value)
        {
            refresh(feature);
            auto* node = dynamic_cast<genapi::Integer*>(feature.node);
            if (node == nullptr or not feature.writable)
            {
                return;
            }
            report(*node, node->set(on_grid(feature, value)));
        }

        // Centred on the sensor. Even offsets keep the Bayer pattern the camera reports.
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

        // The full sensor and the usual sizes that fit it.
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

            ImGui::BeginDisabled(not width.writable or not height.writable or acquiring_);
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

        void draw_ratios()
        {
            for (std::size_t i = 0; i < ratios_.size(); ++i)
            {
                Ratio& ratio = ratios_[i];
                if (not ratio.readable)
                {
                    continue;
                }
                bool const automatic = auto_white_balance_ and i != 1;
                ImGui::BeginDisabled(not ratio.writable or automatic);
                double value = ratio.value;
                if (ImGui::SliderScalar(std::format("{}##ratio", ratio.entry).c_str(), ImGuiDataType_Double, &value, &ratio.min,
                                        &ratio.max, "%.3f"))
                {
                    write(ratio, value);
                }
                ImGui::EndDisabled();
            }
        }

        void draw_controls()
        {
            ImGui::TextUnformatted(std::format("{} {}", found_.info.vendor, found_.info.model).c_str());
            ImGui::TextUnformatted(std::format("serial {}, {}", found_.info.serial, to_string(found_.control.address)).c_str());

            ImGui::SeparatorText("Acquisition");
            ImGui::BeginDisabled(not camera_.device().has_control());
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
            draw(*find("AcquisitionFrameRate"));

            ImGui::SeparatorText("Image format");
            if (acquiring_)
            {
                ImGui::TextDisabled("stop the acquisition to change the format or size");
            }
            for (char const* name : {"PixelFormat", "BinningHorizontal", "BinningVertical", "BinningHorizontalMode", "BinningVerticalMode"})
            {
                draw(*find(name));
            }
            draw_resolution();
            draw(*find("ReverseX"));
            draw(*find("ReverseY"));

            Feature& gain = *find("Gain");
            if (exposure_->node != nullptr or gain.node != nullptr)
            {
                ImGui::SeparatorText("Exposure");
                draw(*exposure_);
                if (exposure_->writable)
                {
                    ImGui::SameLine();
                    ImGui::Checkbox("auto##exposure", &auto_exposure_);
                }
                draw(gain);
            }

            Feature& green_gain = *find("GGain");
            bool const vendor_gains = red_gain_->node != nullptr or green_gain.node != nullptr or blue_gain_->node != nullptr;
            if (standard_white_balance() or vendor_gains)
            {
                ImGui::SeparatorText("White balance");
                if (white_balance_adjustable())
                {
                    if (ImGui::Button("Balance once"))
                    {
                        balance_steps_ = BALANCE_STEPS;
                    }
                    ImGui::SameLine();
                    ImGui::Checkbox("continuous##white balance", &auto_white_balance_);
                    ImGui::TextDisabled("reference: click a neutral area of the image");
                }
                if (standard_white_balance())
                {
                    draw_ratios();
                }
                else
                {
                    draw(*red_gain_);
                    draw(green_gain);
                    draw(*blue_gain_);
                }
            }

            ImGui::SeparatorText("Display");
            if (ImGui::Checkbox("sRGB gamma", &srgb_))
            {
                display_.set_srgb(srgb_);
            }
            if (ImGui::SliderFloat("black level", &black_level_, 0.0f, 0.25f, "%.3f"))
            {
                display_.set_black_level(black_level_);
            }

            ImGui::SeparatorText("Stream");
            ImGui::InputInt("packet size", &wanted_packet_size_, 4, 512);
            ImGui::PopItemWidth();
            ImGui::SameLine();
            if (ImGui::Button("Apply"))
            {
                apply_packet_size();
            }
            if (packet_size_ == 0)
            {
                ImGui::TextDisabled("stream packets: the device's size");
            }
            else
            {
                ImGui::TextDisabled("stream packets: %u bytes", packet_size_);
            }
            ImGui::Text("%.1f fps", fps_);
            if (last_frame_)
            {
                ImGui::Text("%ux%u, pixel format 0x%08X", last_frame_->width, last_frame_->height, last_frame_->pixel_format);
                ImGui::Text("block %llu", static_cast<unsigned long long>(last_frame_->block_id));
            }
            for (std::size_t status = 0; status < statuses_.size(); ++status)
            {
                ImGui::Text("%-16s %llu", status_name(static_cast<FrameStatus>(status)), static_cast<unsigned long long>(statuses_[status]));
            }
            ImGui::Text("%-16s %llu", "skipped blocks", static_cast<unsigned long long>(skipped_));
            if (ImGui::Button("Reset counters"))
            {
                statuses_ = {};
                skipped_ = 0;
            }

            if (not message_.empty())
            {
                ImGui::Separator();
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", message_.c_str());
                ImGui::PopTextWrapPos();
            }
        }

        void draw_image()
        {
            if (last_frame_ and not displayable_)
            {
                ImGui::Text("Pixel format 0x%08X is not displayed", last_frame_->pixel_format);
                return;
            }
            float const width = static_cast<float>(display_.width());
            float const height = static_cast<float>(display_.height());
            if (width == 0.0f)
            {
                return;
            }
            ImVec2 const room = ImGui::GetContentRegionAvail();
            float const zoom = std::min(room.x / width, room.y / height);
            ImGui::Image(static_cast<ImTextureID>(display_.texture()), ImVec2(width * zoom, height * zoom));
            if (not white_balance_adjustable())
            {
                return;
            }

            ImVec2 const origin = ImGui::GetItemRectMin();
            uint32_t const image_width = display_.width();
            uint32_t const image_height = display_.height();
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left) and image_width >= REFERENCE_SIZE and image_height >= REFERENCE_SIZE)
            {
                ImVec2 const mouse = ImGui::GetMousePos();
                int64_t const x = static_cast<int64_t>((mouse.x - origin.x) / zoom) - REFERENCE_SIZE / 2;
                int64_t const y = static_cast<int64_t>((mouse.y - origin.y) / zoom) - REFERENCE_SIZE / 2;
                reference_ = viewer::Region{static_cast<uint32_t>(std::clamp<int64_t>(x, 0, image_width - REFERENCE_SIZE)),
                                            static_cast<uint32_t>(std::clamp<int64_t>(y, 0, image_height - REFERENCE_SIZE)),
                                            REFERENCE_SIZE, REFERENCE_SIZE};
            }
            viewer::Region const patch = reference(image_width, image_height);
            ImGui::GetWindowDrawList()->AddRect(ImVec2(origin.x + static_cast<float>(patch.x) * zoom,
                                                       origin.y + static_cast<float>(patch.y) * zoom),
                                                ImVec2(origin.x + static_cast<float>(patch.x + patch.width) * zoom,
                                                       origin.y + static_cast<float>(patch.y + patch.height) * zoom),
                                                IM_COL32(255, 255, 255, 200));
        }

        gev::Discovered const& found_;
        gev::Camera& camera_;
        std::unique_ptr<gev::Stream> stream_;
        viewer::Display& display_;
        std::vector<std::vector<uint8_t>> buffers_;

        std::array<Feature, FEATURES.size()> features_;
        Feature* exposure_{nullptr};
        bool auto_exposure_{false};
        steady_clock::time_point exposure_written_{};
        Feature* red_gain_{nullptr};
        Feature* blue_gain_{nullptr};
        bool auto_white_balance_{false};
        int balance_steps_{0};
        std::optional<viewer::Region> reference_;
        bool srgb_{true};
        float black_level_{0.0f};
        genapi::Enumeration* ratio_selector_{nullptr};
        genapi::Float* balance_ratio_{nullptr};
        std::array<Ratio, 3> ratios_{{{"Red"}, {"Green"}, {"Blue"}}};
        steady_clock::time_point white_balance_written_{};
        uint16_t packet_size_;
        int wanted_packet_size_;
        bool acquiring_{false};
        std::string message_;

        std::array<uint64_t, 4> statuses_{};
        uint64_t skipped_{0};
        std::optional<uint64_t> last_block_;
        std::optional<Frame> last_frame_;
        int fps_frames_{0};
        steady_clock::time_point fps_since_{steady_clock::now()};
        double fps_{0.0};

        bool displayable_{true};
    };
}

int main(int argc, char* argv[])
{
    argparse::ArgumentParser program{"kickcam_viewer", KICKCAM_GIT_DESCRIBE};
    program.add_description("Stream a GigE Vision camera into a window.");
    program.add_argument("device").help("IP address, MAC address, serial number or user-defined name; the first device found by default").nargs(argparse::nargs_pattern::optional);
    program.add_argument("--timeout").help("discovery timeout in ms").metavar("MS").default_value(1000).scan<'i', int>();
    program.add_argument("--packet-size").help("largest stream packet size to try, the interface MTU by default").metavar("BYTES").scan<'i', int>();
    try
    {
        program.parse_args(argc, argv);
    }
    catch (std::exception const& error)
    {
        std::cerr << error.what() << '\n' << program;
        return 2;
    }

    milliseconds const timeout{program.get<int>("--timeout")};
    auto devices = gev::discover(timeout);
    if (not devices)
    {
        std::cerr << std::format("discovery: {}\n", devices.error().message());
        if (not program.present("device"))
        {
            return 1;
        }
        devices.emplace();
    }
    result<gev::Discovered, std::string> found = std::unexpected("no GigE Vision device found");
    if (program.present("device"))
    {
        found = tools::find_device(*devices, program.get<std::string>("device"), timeout);
    }
    else if (not devices->empty())
    {
        found = devices->front();
    }
    if (not found)
    {
        std::cerr << found.error() << '\n';
        return 1;
    }

    auto camera = gev::Camera::open(found->control);
    if (not camera)
    {
        std::cerr << std::format("open: {} {}\n", camera.error().code.message(), camera.error().detail);
        return 1;
    }
    auto& device = camera->device();
    auto taken = device.take_control(false);
    if (not taken)
    {
        std::cerr << std::format("take control: {}\n", taken.error().message());
        return 1;
    }
    auto stream = gev::Stream::open(device);
    if (not stream)
    {
        std::cerr << std::format("stream: {}\n", stream.error().message());
        return 1;
    }
    result<uint32_t> max_packet_size = gev::interface_mtu(found->control.interface_index);
    if (auto wanted = program.present<int>("--packet-size"))
    {
        max_packet_size = static_cast<uint32_t>(*wanted);
    }
    uint16_t packet_size = 0;
    if (max_packet_size)
    {
        auto negotiated = (*stream)->negotiate_packet_size(static_cast<uint16_t>(std::min<uint32_t>(*max_packet_size, UINT16_MAX)));
        if (negotiated)
        {
            packet_size = *negotiated;
        }
        else
        {
            std::cerr << std::format("packet size test: {}, keeping the device's packet size\n", negotiated.error().message());
        }
    }
    viewer::GuiApp app{std::format("kickcam_viewer - {} {}", found->info.model, found->info.serial), 1280, 800};
    if (not app.valid())
    {
        std::cerr << "cannot open a window\n";
        return 1;
    }
    auto display = viewer::Display::create(app.glsl_version());
    if (not display)
    {
        std::cerr << std::format("display: {}\n", display.error());
        return 1;
    }
    Viewer viewer{*found, *camera, std::move(*stream), packet_size, **display};
    viewer.start();
    std::signal(SIGINT, [](int) { interrupted = 1; });
    std::signal(SIGTERM, [](int) { interrupted = 1; });
    while (not interrupted and app.begin_frame())
    {
        viewer.poll();
        viewer.draw(app.scale());
        app.end_frame();
    }
    return 0;
}
