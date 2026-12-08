#include <argparse/argparse.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <csignal>
#include <format>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "imgui.h"

#include "kickcam/Control.h"
#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/gev/Camera.h"
#include "kickcam/gev/Discovery.h"
#include "kickcam/gev/Network.h"
#include "kickcam/gev/Stream.h"
#include "kickcam/processing/Format.h"
#include "kickcam/processing/Selector.h"
#include "kickcam/processing/Statistics.h"
#if defined(__linux__)
#include "kickcam/playerone/Camera.h"
#include "kickcam/playerone/Stream.h"
#include "kickcam/realsense/Camera.h"
#include "kickcam/realsense/Stream.h"
#include "kickcam/u3v/Camera.h"
#include "kickcam/u3v/Stream.h"
#include "kickcam/touptek/Camera.h"
#include "kickcam/touptek/Stream.h"
#include "kickcam/uvc/Camera.h"
#include "kickcam/uvc/Stream.h"
#endif
#include "kickcam/version.h"

#include "Display.h"
#include "GuiApp.h"
#include "Labels.h"
#include "Picker.h"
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
    constexpr std::array<char const*, 22> FEATURES{"PixelFormat", "BinningHorizontal", "BinningVertical", "BinningHorizontalMode",
                                                   "BinningVerticalMode", "Width", "Height", "OffsetX", "OffsetY", "FrameSize",
                                                   "AcquisitionFrameRateEnable", "AcquisitionFrameRate", "ExposureAuto", "ExposureTime",
                                                   "GainAuto", "Gain", "Gamma", "BalanceWhiteAuto", "ReverseX", "ReverseY", "WidthMax",
                                                   "HeightMax"};

    // The first ones change the payload, which the stream's buffers are sized for: they are written only while the
    // acquisition is stopped.
    constexpr std::size_t PAYLOAD_FEATURES = 10;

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
    constexpr processing::Step EXPOSURE_STEP{.rate = 1.0, .max_factor = 4.0, .tolerance = 0.05};
    // The GE134GC's colour gains act about quadratically: half the step, in log terms, keeps the loop stable, and still
    // converges on linear ones.
    constexpr processing::Step BALANCE_STEP{.rate = 0.5, .max_factor = 1.25, .tolerance = 0.02};

    constexpr std::array<char const*, 3> COLOUR_NAMES{"Red", "Green", "Blue"};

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

#if defined(__linux__)
    using Camera = std::variant<gev::Camera, uvc::Camera, playerone::Camera, realsense::Camera, u3v::Camera, touptek::Camera>;
#else
    using Camera = std::variant<gev::Camera>;
#endif

    result<std::unique_ptr<Stream>> open_stream(gev::Camera& camera)
    {
        return gev::Stream::open(camera.device());
    }

#if defined(__linux__)
    result<std::unique_ptr<Stream>> open_stream(uvc::Camera& camera)
    {
        return uvc::Stream::open(camera.device());
    }

    result<std::unique_ptr<Stream>> open_stream(realsense::Camera& camera)
    {
        return realsense::Stream::open(camera.device());
    }

    result<std::unique_ptr<Stream>> open_stream(playerone::Camera& camera)
    {
        // Polled once a GUI frame, the stream needs about 8 MiB queued at full rate; the default usbfs_memory_mb is 16.
        return playerone::Stream::open(camera.device(), {8 << 20});
    }

    result<std::unique_ptr<Stream>> open_stream(u3v::Camera& camera)
    {
        return u3v::Stream::open(camera.device());
    }

    result<std::unique_ptr<Stream>> open_stream(touptek::Camera& camera)
    {
        return touptek::Stream::open(camera.device());
    }
#endif

    // Feature values are read at start, after a write, and when the acquisition starts or stops, not every frame: each
    // read is a round trip to the camera.
    class Viewer
    {
    public:
        // A GigE Vision stream gets the largest packet size up to max_packet_size that reaches the host; 0 keeps the
        // device's.
        Viewer(std::string name, std::string detail, Camera camera, std::unique_ptr<Stream> stream, int max_packet_size,
               viewer::Display& display)
            : name_{std::move(name)}
            , detail_{std::move(detail)}
            , camera_{std::move(camera)}
            , stream_{std::move(stream)}
            , display_{display}
            , wanted_packet_size_{max_packet_size}
        {
            for (std::size_t i = 0; i < FEATURES.size(); ++i)
            {
                features_[i].node = features().get(FEATURES[i]);
                features_[i].shapes_payload = i < PAYLOAD_FEATURES;
            }
            exposure_ = find("ExposureTime");
            auto* coordinate = features().get<genapi::Enumeration>("Scan3dCoordinateSelector");
            if (coordinate != nullptr and coordinate->access().transform(genapi::writable).value_or(false))
            {
                report(*coordinate, coordinate->set("CoordinateC"));
            }
            if (wanted_packet_size_ != 0)
            {
                negotiate_packet_size();
            }
            refresh_all();
        }

        ~Viewer()
        {
            if (acquiring_)
            {
                execute("AcquisitionStop");
                lock(0);
            }
        }

        Viewer(Viewer const&) = delete;
        Viewer& operator=(Viewer const&) = delete;

        void start()
        {
            lock(1);
            if (fit_buffers() and execute("AcquisitionStart"))
            {
                acquiring_ = true;
                last_block_.reset();
            }
            else
            {
                lock(0);
            }
            refresh_all();
        }

        void stop()
        {
            if (execute("AcquisitionStop"))
            {
                acquiring_ = false;
                lock(0);
            }
            refresh_all();
        }

        // Keeps control of a GigE Vision device, and takes the frames finished since the last call.
        void poll()
        {
            gev::Device* device = gev_device();
            if (device != nullptr and device->has_control())
            {
                auto alive = device->heartbeat();
                if (not alive)
                {
                    message_ = std::format("heartbeat: {}", alive.error().message());
                    if (not device->has_control())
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
            // Bounded: a buffer the stream keeps rejecting would come back on every call.
            std::optional<Frame> latest;
            for (std::size_t taken = 0; taken < buffers_.size(); ++taken)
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
                // The last image stays: cameras send a few broken frames, as the OBSBOT Meet SE after a mode change.
                auto shown = display_.show(*latest);
                if (not shown)
                {
                    message_ = std::format("frame {} not shown: {}", latest->block_id, shown.error());
                }
                adjust_exposure(*latest);
                adjust_white_balance(*latest);
                stream_->queue(latest->buffer);
            }
        }

        // False once the user closed the camera.
        bool draw(float scale)
        {
            ImGui::BeginChild("controls", ImVec2(380.0f * scale, 0.0f), ImGuiChildFlags_Borders);
            draw_controls();
            ImGui::EndChild();
            ImGui::SameLine();
            ImGui::BeginChild("image");
            draw_image();
            ImGui::EndChild();
            return not closed_;
        }

    private:
        genapi::NodeMap& features()
        {
            return std::visit([](auto& camera) -> genapi::NodeMap& { return camera.features(); }, camera_);
        }

        // Null for another transport.
        gev::Device* gev_device()
        {
            auto* camera = std::get_if<gev::Camera>(&camera_);
            if (camera == nullptr)
            {
                return nullptr;
            }
            return &camera->device();
        }

        // TLParamsLocked, when the XML has it writable: set while acquiring.
        void lock(int64_t value)
        {
            auto* locked = features().get<genapi::Integer>("TLParamsLocked");
            if (locked != nullptr and locked->access().transform(genapi::writable).value_or(false))
            {
                report(*locked, locked->set(value));
            }
        }

        bool execute(char const* name)
        {
            auto* command = features().get<genapi::Command>(name);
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
                // The entries available may follow other features, as the frame sizes follow the pixel format.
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
            for (auto& feature : features_)
            {
                refresh(feature);
            }
            refresh_balance();
            // SFNC: the raw depth times Scan3dCoordinateScale plus Scan3dCoordinateOffset is in Scan3dDistanceUnit,
            // millimetres by default; Pixel is a disparity.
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

        // Scales the exposure towards EXPOSURE_TARGET, at most every 200 ms so the last write shows in the frame.
        void adjust_exposure(Frame const& frame)
        {
            auto const now = steady_clock::now();
            if (not auto_exposure_ or not exposure_->writable or now - exposure_stepped_ < 200ms)
            {
                return;
            }
            auto level = viewer::mean_level(frame);
            if (not level)
            {
                return;
            }
            exposure_stepped_ = now;
            auto stepped = step_feature(features(), "ExposureTime", EXPOSURE_TARGET / *level, EXPOSURE_STEP);
            if (not stepped)
            {
                message_ = std::format("ExposureTime: {}", stepped.error().message());
                return;
            }
            if (*stepped)
            {
                refresh(*exposure_);
            }
        }

        void refresh_balance()
        {
            for (Colour colour : COLOURS)
            {
                balance_[channel(colour)] = read_balance(features(), colour);
            }
        }

        bool white_balance_adjustable() const
        {
            auto const& red = balance_[channel(Colour::red)];
            auto const& blue = balance_[channel(Colour::blue)];
            return red and red->writable and blue and blue->writable;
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
            if ((not auto_white_balance_ and not once) or not white_balance_adjustable() or now - white_balance_written_ < interval)
            {
                return;
            }
            processing::Statistics statistics;
            auto measured = viewer::crop(frame, region).and_then([&](Frame const& patch)
            {
                return processing::accumulate(patch, 0.0f, 1.0f, 0, patch.height, statistics);
            });
            auto gains = measured.and_then([&] { return processing::grey_world(statistics); });
            if (not gains)
            {
                balance_steps_ = 0;
                return;
            }
            white_balance_written_ = now;
            auto stepped = step_white_balance(features(), *gains, BALANCE_STEP);
            if (not stepped)
            {
                message_ = std::format("white balance: {}", stepped.error().message());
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
        }

        // The stream negotiates the size, then keeps it to place the payload: the device's GevSCPSPacketSize must not
        // change behind it.
        void negotiate_packet_size()
        {
            auto* stream = dynamic_cast<gev::Stream*>(stream_.get());
            if (stream == nullptr)
            {
                return;
            }
            auto negotiated = stream->negotiate_packet_size(static_cast<uint16_t>(std::clamp(wanted_packet_size_, 576, 65535)));
            if (negotiated)
            {
                packet_size_ = *negotiated;
            }
            else
            {
                message_ = std::format("packet size: {}", negotiated.error().message());
            }
            wanted_packet_size_ = packet_size_;
        }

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
            negotiate_packet_size();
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
            auto* node = features().get<genapi::Integer>("PayloadSize");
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
                auto stream = std::visit([](auto& camera) { return open_stream(camera); }, camera_);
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
            bool const automatic = &feature == exposure_ and auto_exposure_;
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

        void draw_balance()
        {
            for (Colour colour : COLOURS)
            {
                result<Setting>& cached = balance_[channel(colour)];
                if (not cached)
                {
                    continue;
                }
                Setting gain = *cached;
                char const* name = COLOUR_NAMES[channel(colour)];
                bool const automatic = auto_white_balance_ and colour != Colour::green;
                ImGui::BeginDisabled(not gain.writable or automatic);
                if (ImGui::SliderScalar(std::format("{}##balance", name).c_str(), ImGuiDataType_Double, &gain.value, &gain.min,
                                        &gain.max, "%.4g"))
                {
                    auto written = write_balance(features(), colour, gain.value);
                    if (not written)
                    {
                        message_ = std::format("{} balance: {}", name, written.error().message());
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
                closed_ = true;
            }

            ImGui::SeparatorText("Acquisition");
            gev::Device* device = gev_device();
            ImGui::BeginDisabled(device != nullptr and not device->has_control());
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
            if (acquiring_)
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
                if (exposure_->writable)
                {
                    ImGui::SameLine();
                    ImGui::Checkbox("auto##exposure", &auto_exposure_);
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
                draw_balance();
            }

            ImGui::SeparatorText("Display");
            processing::Layout layout = processing::Layout::mono;
            if (last_frame_)
            {
                auto format = processing::format_of(last_frame_->pixel_format);
                if (format)
                {
                    layout = format->layout;
                }
            }
            if (layout == processing::Layout::depth)
            {
                draw_depth_range();
            }
            else
            {
                bool srgb = display_.srgb();
                if (not viewer::gamma_encoded(layout) and ImGui::Checkbox("sRGB gamma", &srgb))
                {
                    display_.set_srgb(srgb);
                }
                float black_level = display_.black_level();
                if (ImGui::SliderFloat("black level", &black_level, 0.0f, 0.25f, "%.3f"))
                {
                    display_.set_black_level(black_level);
                }
            }
            if (layout == processing::Layout::bayer)
            {
                int quality = static_cast<int>(display_.quality());
                if (ImGui::Combo("demosaic", &quality, "proper\0fast\0"))
                {
                    display_.set_quality(static_cast<processing::Quality>(quality));
                }
                ImGui::TextDisabled("%s", display_.backend().c_str());
            }

            ImGui::SeparatorText("Stream");
            if (device != nullptr)
            {
                ImGui::InputInt("packet size", &wanted_packet_size_, 4, 512);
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
            }
            ImGui::PopItemWidth();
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

        // In the camera's units, or in metres when it gives their scale.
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

        std::string name_;
        std::string detail_;
        Camera camera_;
        std::vector<std::vector<uint8_t>> buffers_;
        std::unique_ptr<Stream> stream_; // declared after camera_ and buffers_: it refers to them
        viewer::Display& display_;

        std::array<Feature, FEATURES.size()> features_;
        Feature* exposure_{nullptr};
        bool auto_exposure_{false};
        steady_clock::time_point exposure_stepped_{};
        bool auto_white_balance_{false};
        int balance_steps_{0};
        std::optional<viewer::Region> reference_;
        std::array<result<Setting>, 3> balance_; // red, green, blue
        steady_clock::time_point white_balance_written_{};
        uint16_t packet_size_{0};
        int wanted_packet_size_;
        bool acquiring_{false};
        bool closed_{false};
        std::string message_;

        std::array<uint64_t, 4> statuses_{};
        uint64_t skipped_{0};
        std::optional<uint64_t> last_block_;
        std::optional<Frame> last_frame_;
        int fps_frames_{0};
        steady_clock::time_point fps_since_{steady_clock::now()};
        double fps_{0.0};

        double metres_per_unit_{0.0}; // 0 when the camera does not give the depth scale
        double metres_offset_{0.0};
    };

    std::string open_error(Error const& error)
    {
        return std::format("open: {} {}", error.code.message(), error.detail);
    }

    // Starts the acquisition.
    result<std::unique_ptr<Viewer>, std::string> view(std::string name, std::string detail, Camera camera, int max_packet_size,
                                                      viewer::Display& display)
    {
        auto stream = std::visit([](auto& opened) { return open_stream(opened); }, camera);
        if (not stream)
        {
            return std::unexpected(std::format("stream: {}", stream.error().message()));
        }
        auto viewer = std::make_unique<Viewer>(std::move(name), std::move(detail), std::move(camera), std::move(*stream),
                                               max_packet_size, display);
        viewer->start();
        return viewer;
    }

    // max_packet_size 0 means the interface MTU.
    result<std::unique_ptr<Viewer>, std::string> open(gev::Discovered const& found, int max_packet_size, viewer::Display& display)
    {
        auto camera = gev::Camera::open(found.control);
        if (not camera)
        {
            return std::unexpected(open_error(camera.error()));
        }
        auto taken = camera->device().take_control(false);
        if (not taken)
        {
            return std::unexpected(std::format("take control: {}", taken.error().message()));
        }
        if (max_packet_size == 0)
        {
            auto mtu = gev::interface_mtu(found.control.interface_index);
            if (mtu)
            {
                max_packet_size = static_cast<int>(std::min<uint32_t>(*mtu, UINT16_MAX));
            }
        }
        return view(std::format("{} {}", found.info.vendor, found.info.model),
                    std::format("serial {}, {}", found.info.serial, to_string(found.control.address)), std::move(*camera),
                    max_packet_size, display);
    }

#if defined(__linux__)
    result<std::unique_ptr<Viewer>, std::string> open(uvc::Discovered const& found, int, viewer::Display& display)
    {
        auto camera = uvc::Camera::open(found.id);
        if (not camera)
        {
            return std::unexpected(open_error(camera.error()));
        }
        std::string detail = found.id;
        if (not found.info.serial.empty())
        {
            detail = std::format("serial {}, {}", found.info.serial, found.id);
        }
        return view(found.source, detail, std::move(*camera), 0, display);
    }

    result<std::unique_ptr<Viewer>, std::string> open(realsense::Discovered const& found, int, viewer::Display& display)
    {
        auto camera = realsense::Camera::open(found.id);
        if (not camera)
        {
            return std::unexpected(open_error(camera.error()));
        }
        return view(found.source, std::format("serial {}, {}", found.info.serial, found.id), std::move(*camera), 0, display);
    }

    template<typename UsbCamera, typename Discovered>
    result<std::unique_ptr<Viewer>, std::string> open_usb(Discovered const& found, viewer::Display& display)
    {
        auto camera = UsbCamera::open(found.id);
        if (not camera)
        {
            return std::unexpected(open_error(camera.error()));
        }
        std::string detail = found.bus;
        if (not found.info.serial.empty())
        {
            detail = std::format("serial {}, {}", found.info.serial, found.bus);
        }
        return view(std::format("{} {}", found.info.vendor, found.info.model), detail, std::move(*camera), 0, display);
    }

    result<std::unique_ptr<Viewer>, std::string> open(playerone::Discovered const& found, int, viewer::Display& display)
    {
        return open_usb<playerone::Camera>(found, display);
    }

    result<std::unique_ptr<Viewer>, std::string> open(touptek::Discovered const& found, int, viewer::Display& display)
    {
        return open_usb<touptek::Camera>(found, display);
    }

    result<std::unique_ptr<Viewer>, std::string> open(u3v::Discovered const& found, int, viewer::Display& display)
    {
        return open_usb<u3v::Camera>(found, display);
    }
#endif

    result<std::unique_ptr<Viewer>, std::string> open(tools::Found const& found, int max_packet_size, viewer::Display& display)
    {
        return std::visit([&](auto const& camera) { return open(camera, max_packet_size, display); }, found);
    }
}

int main(int argc, char* argv[])
{
    argparse::ArgumentParser program{"kickcam_viewer", KICKCAM_GIT_DESCRIBE};
    program.add_description("Stream a GigE Vision camera, a UVC source, a Player One, a Touptek or a USB3 Vision camera into a window.");
    program.add_argument("device")
    .help("IP address, MAC address, serial number or user-defined name of a GigE Vision device; video node or bus/source of a UVC source; "
          "USB node, port or serial number of a Player One, Touptek or USB3 Vision camera; without it, the window lists the cameras found")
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
    auto converter = processing::Selector::create(backend, 1, 1);
    if (not converter)
    {
        std::println(stderr, "--backend vulkan: {}", converter.error().message());
        return 1;
    }

    milliseconds const timeout{program.get<int>("--timeout")};
    int const max_packet_size = program.get<int>("--packet-size");
    std::optional<tools::Found> wanted;
    if (program.present("device"))
    {
        auto found = tools::find_camera(program.get<std::string>("device"), timeout);
        if (not found)
        {
            std::println(stderr, "{}", found.error());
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
    auto display = viewer::Display::create(app.glsl_version(), std::make_unique<processing::Selector>(std::move(*converter)));
    if (not display)
    {
        std::println(stderr, "display: {}", display.error());
        return 1;
    }
    std::unique_ptr<Viewer> viewer;
    if (wanted)
    {
        auto opened = open(*wanted, max_packet_size, **display);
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
        if (viewer != nullptr)
        {
            viewer->poll();
            if (not viewer->draw(app.scale()))
            {
                viewer.reset();
            }
        }
        else if (auto chosen = picker.draw())
        {
            auto opened = open(*chosen, max_packet_size, **display);
            if (opened)
            {
                viewer = std::move(*opened);
            }
            else
            {
                picker.set_message(opened.error());
            }
        }
        app.end_frame();
    }
    return 0;
}
