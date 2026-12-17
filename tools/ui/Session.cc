#include "Session.h"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <span>
#include <utility>

#include "kickcam/Stream.h"
#include "kickcam/genapi/NodeMap.h"

#include "Labels.h"
#include "Pixels.h"

namespace kickcam::ui
{
    namespace
    {
        constexpr int BUFFERS = 8;
        constexpr std::size_t MAX_PAYLOAD_SIZE = 1 << 28;
        constexpr std::size_t HISTORY = 60;
        constexpr uint64_t HISTOGRAM_EVERY = 4; // frames
        constexpr auto LOOK_EVERY = std::chrono::milliseconds{250};
        constexpr auto SETTLE_WAIT = std::chrono::seconds{1}; // for a conversion before its buffers go

        bool decoded_on_display(Frame const& frame)
        {
            auto const format = processing::format_of(frame.pixel_format);
            return format and (format->layout == processing::Layout::jpeg or format->layout == processing::Layout::yuyv
                               or format->layout == processing::Layout::uyvy);
        }

        constexpr std::array<char const*, 23> FEATURES{"PixelFormat", "BinningHorizontal", "BinningVertical", "BinningHorizontalMode",
                                                       "BinningVerticalMode", "Width", "Height", "OffsetX", "OffsetY", "FrameSize",
                                                       "AcquisitionFrameRateEnable", "AcquisitionFrameRate", "ExposureAuto", "ExposureTime",
                                                       "GainAuto", "Gain", "Gamma", "BalanceWhiteAuto", "ReverseX", "ReverseY", "WidthMax",
                                                       "HeightMax", "TriggerMode"};

        // Changing these features can change PayloadSize. Stop acquisition before writing them.
        constexpr std::size_t PAYLOAD_FEATURES = 10;

        constexpr int BALANCE_STEPS = 30; // the most measurements of a one-shot balance, which ends once settled

        constexpr double HIGHLIGHTS = 0.02;
        constexpr double ENCODED_TARGET = 110.0 / 255.0; // mid-grey on samples encoded for the screen
        constexpr double LINEAR_TARGET = 0.18;
        constexpr processing::Exposure UNBOUNDED{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};

        // Each zone's share of the three channels, 1 for the heaviest.
        std::array<float, processing::ZONES * processing::ZONES>
        weights(std::array<std::array<double, 3>, processing::ZONES * processing::ZONES> const& zones)
        {
            std::array<float, processing::ZONES * processing::ZONES> weight{};
            double heaviest = 0.0;
            for (std::array<double, 3> const& zone : zones)
            {
                heaviest = std::max(heaviest, zone[0] + zone[1] + zone[2]);
            }
            if (heaviest <= 0.0)
            {
                return weight;
            }
            for (std::size_t zone = 0; zone < zones.size(); ++zone)
            {
                weight[zone] = static_cast<float>((zones[zone][0] + zones[zone][1] + zones[zone][2]) / heaviest);
            }
            return weight;
        }

        std::size_t index_of(std::string_view name)
        {
            auto const at = std::ranges::find(FEATURES, name);
            assert(at != FEATURES.end());
            return static_cast<std::size_t>(at - FEATURES.begin());
        }

        std::string explain(Error const& error)
        {
            if (not error.detail.empty())
            {
                return error.detail;
            }
            return error.message();
        }
    }

    char const* explain(Balanced outcome)
    {
        switch (outcome)
        {
            case Balanced::none:        { return ""; }
            case Balanced::running:     { return "Balancing..."; }
            case Balanced::settled:     { return "Balanced."; }
            case Balanced::no_sample:   { return "Nothing to measure: pick an area on the image."; }
            case Balanced::no_estimate: { return "No neutral estimate: aim at something white or grey, well lit."; }
            case Balanced::limit:       { return "Stopped without settling: the gains may be off. Try another area or strategy."; }
        }
        return "";
    }

    Session::Session(Launch launch, std::unique_ptr<AnyCamera> camera, Display& display, Display& plain, Log& log)
        : launch_{std::move(launch)}
        , camera_{std::move(camera)}
        , display_{display}
        , plain_{plain}
        , log_{log}
        , wanted_packet_size_{launch_.options.gev_stream.packet_size}
    {
        Discovered const& found = launch_.found;
        name_ = name_of(found.info);
        if (not found.source.empty())
        {
            name_ = std::format("{} / {}", name_, found.source);
        }
        transport_ = transport_of(found.spec);
        address_ = found.spec.substr(found.spec.find(':') + 1);
        if (not found.location.empty())
        {
            address_ = found.location;
        }
        file_ = parameter_file(found);

        features_.resize(FEATURES.size());
        for (std::size_t i = 0; i < FEATURES.size(); ++i)
        {
            features_[i].node = features().get(FEATURES[i]);
            features_[i].shapes_payload = i < PAYLOAD_FEATURES;
        }
        auto* coordinate = features().get<genapi::Enumeration>("Scan3dCoordinateSelector");
        if (coordinate != nullptr and coordinate->access().transform(genapi::writable).value_or(false))
        {
            report(*coordinate, coordinate->set("CoordinateC"));
        }
        plain_.set_colour({1.0f, 1.0f, 1.0f}, processing::IDENTITY, {});
        set_colour(launch_.colour);
        refresh_all();
        if (launch_.carried)
        {
            ParameterFile& carried = *launch_.carried;
            file_ = std::move(carried.path);
            dirty_ = carried.dirty;
            saved_at_ = carried.saved_at;
            loaded_ = carried.loaded;
            partial_load_ = std::move(carried.partial_load);
            baseline_ = std::move(carried.baseline);
            launch_.carried.reset();
        }
        else
        {
            baseline_ = read_parameters(features()).settings;
        }
    }

    Session::~Session()
    {
        unpin();
    }

    Launch const& Session::launch() const
    {
        return launch_;
    }

    std::string const& Session::name() const
    {
        return name_;
    }

    std::string const& Session::transport() const
    {
        return transport_;
    }

    std::string const& Session::address() const
    {
        return address_;
    }

    genapi::NodeMap& Session::features()
    {
        return camera_->features();
    }

    bool Session::gev() const
    {
        return dynamic_cast<gev::Device*>(&camera_->device()) != nullptr;
    }

    Next Session::take_next()
    {
        return std::exchange(next_, Next::stay);
    }

    void Session::start()
    {
        remembered_ = read_parameters(features()).settings;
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
        settle();
        if (buffers_.empty() or buffers_.front().size() != *size)
        {
            allocate(*size);
        }
        std::vector<std::span<uint8_t>> const spans(buffers_.begin(), buffers_.end());
        camera_->start(spans);
        acquiring_ = true;
        changing_ = true;
        frame_at_.reset();
        display_error_.clear();
        status_ = {};
        counted_from_ = {};
        second_from_ = {};
    }

    void Session::allocate(std::size_t size)
    {
        unpin();
        buffers_.assign(BUFFERS, FrameBuffer(size));
        pin();
    }

    void Session::pin()
    {
        if (buffers_.empty())
        {
            return;
        }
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
            log_.info(std::format("Pinned {} frame buffers of {} bytes in {}.", pinned, buffers_.front().size(), display_.backend()));
            return;
        }
        log_.warning(std::format("Pinned {} of {} frame buffers in {}: {}. The others are copied.", pinned, buffers_.size(),
                                 display_.backend(), refused.error().message()));
    }

    result<void, std::string> Session::set_backend(processing::Backend backend)
    {
        processing::Backend const before = display_.chosen_backend();
        for (Display* display : {&display_, &plain_})
        {
            if (auto done = display->finish(SETTLE_WAIT); not done)
            {
                log_.error(std::format("conversion: {}", done.error()));
            }
        }
        if (display_.converting() or plain_.converting())
        {
            return std::unexpected(std::string{"a conversion is still running: try again"});
        }
        if (held_)
        {
            if (Stream* stream = camera_->stream(); stream != nullptr)
            {
                stream->queue(*held_);
            }
            held_.reset();
        }
        if (auto changed = display_.set_backend(backend); not changed)
        {
            return changed;
        }
        if (auto changed = plain_.set_backend(backend); not changed)
        {
            if (auto restored = display_.set_backend(before); not restored)
            {
                log_.error(restored.error());
            }
            pin();
            return changed;
        }
        pin();
        log_.info(std::format("Bayer conversion: {}.", display_.backend()));
        return {};
    }

    void Session::settle()
    {
        for (Display* display : {&display_, &plain_})
        {
            if (auto done = display->finish(SETTLE_WAIT); not done)
            {
                log_.error(std::format("conversion: {}", done.error()));
            }
        }
        held_.reset();
    }

    void Session::unpin()
    {
        settle();
        for (FrameBuffer& buffer : buffers_)
        {
            display_.unpin(buffer);
        }
    }

    void Session::stop()
    {
        if (not snapshot_folder_.empty())
        {
            snapshot_folder_.clear();
            log_.warning("Snapshot cancelled: the stream stopped before a frame showed.");
        }
        camera_->stop();
        acquiring_ = false;
        changing_ = true;
    }

    bool Session::acquiring() const
    {
        return acquiring_;
    }

    bool Session::changing() const
    {
        return changing_;
    }

    bool Session::streaming() const
    {
        return acquiring_ and not changing_;
    }

    bool Session::locked() const
    {
        return acquiring_ or changing_;
    }

    void Session::restart_with(std::string_view what, std::function<void()> change)
    {
        if (not locked())
        {
            change();
            return;
        }
        if (after_stop_)
        {
            after_stop_ = [first = std::move(after_stop_), then = std::move(change)]
            {
                first();
                then();
            };
            return;
        }
        log_.info(std::format("Stopping the stream to {}...", what));
        after_stop_ = std::move(change);
        applying_ = true;
        if (acquiring_)
        {
            stop();
        }
    }

    bool Session::applying() const
    {
        return applying_;
    }

    bool Session::needs_restart(Feature const& feature) const
    {
        return feature.node != nullptr and needs_restart(feature.node->name(), feature.writable);
    }

    bool Session::needs_restart(std::string_view name, bool writable) const
    {
        if (not locked())
        {
            return false;
        }
        auto const known = std::ranges::find(FEATURES, name);
        if (known != FEATURES.end() and static_cast<std::size_t>(known - FEATURES.begin()) < PAYLOAD_FEATURES)
        {
            return true;
        }
        return not writable and std::ranges::find(remembered_, name, &Setting::feature) != remembered_.end();
    }

    char const* Session::driven(std::string_view name) const
    {
        if (auto_exposure_ and (name == "ExposureTime" or name == "Gain"))
        {
            return "KickCam auto exposure sets it. Choose Off on the Capture page to set it by hand.";
        }
        if ((auto_white_balance_ or balance_steps_ > 0) and name == "BalanceRatio")
        {
            return "KickCam white balance sets it. Choose Manual on the Capture page to set it by hand.";
        }
        return nullptr;
    }

    char const* Session::start_blocked() const
    {
        if (lost_)
        {
            return "The camera stopped answering: open it again.";
        }
        auto const* device = dynamic_cast<gev::Device const*>(&camera_->device());
        if (device != nullptr and not device->has_control())
        {
            return "Another host controls this camera.";
        }
        if (changing_ and not acquiring_)
        {
            return "The camera is stopping.";
        }
        return nullptr;
    }

    void Session::lose()
    {
        lost_ = true;
        log_.error(std::format("{} stopped answering: open it again.", name_));
        camera_->abandon();
        after_stop_ = nullptr;
        applying_ = false;
        if (acquiring_)
        {
            stop();
        }
    }

    void Session::poll()
    {
        auto stepped = camera_->step();
        if (not stepped and stepped.error() != Errc::again and not lost_)
        {
            log_.error(std::format("camera: {}", stepped.error().message()));
            if (stepped.error() == Errc::device_lost)
            {
                lose();
            }
        }
        // A failed start or stop has finished once a later step succeeds.
        if (changing_ and stepped)
        {
            changing_ = false;
            acquiring_ = camera_->stream() != nullptr;
            if (acquiring_)
            {
                wanted_packet_size_ = camera_->stream()->status().packet_size;
            }
            refresh_all();
            // start() sets acquiring_ before the stream exists: nothing after it may read the stream.
            if (after_stop_ and not acquiring_)
            {
                std::function<void()> const change = std::move(after_stop_);
                after_stop_ = nullptr;
                std::size_t const before = log_.errors();
                change();
                failed_changes_ = log_.errors() - before;
                start();
                applying_ = changing_;
            }
            else if (applying_)
            {
                applying_ = false;
                if (acquiring_ and failed_changes_ > 0)
                {
                    log_.warning(std::format("Stream restarted, {} change(s) refused: see the errors above.", failed_changes_));
                }
            }
        }

        auto const now = steady_clock::now();
        if (now - fps_since_ >= 1s)
        {
            fps_ = static_cast<double>(status_.frames_complete - second_from_.frames_complete)
                   / std::chrono::duration<double>(now - fps_since_).count();
            auto healthy = check(second_from_, status_, {.incomplete = 0.0, .missed = 0.0, .dropped = 0.0});
            health_.clear();
            if (not healthy)
            {
                health_ = healthy.error().detail;
            }
            second_from_ = status_;
            fps_since_ = now;
            if (acquiring_)
            {
                fps_history_.push_back(static_cast<float>(fps_));
                if (fps_history_.size() > HISTORY)
                {
                    fps_history_.pop_front();
                }
            }
        }

        Stream* stream = camera_->stream();
        if (stream == nullptr)
        {
            return;
        }
        finish_showing(*stream);
        auto latest = newest(*stream, buffers_.size());
        status_ = stream->status();
        if (not latest)
        {
            if (latest.error() != Errc::timeout)
            {
                log_.error(std::format("stream: {}", latest.error().message()));
            }
            if (latest.error() == Errc::device_lost or stream->lost())
            {
                lose();
            }
            return;
        }
        last_frame_ = *latest;
        frame_at_ = now;
        if (calibration_.running())
        {
            if (calibration_.add(*latest))
            {
                processing::ColorFit const& fitted = *calibration_.fitted();
                set_colour({fitted.gains, fitted.matrix, fitted.black_offsets});
                fitted_ = true;
                colour_from_fit_ = true;
                fitted_at_ = std::chrono::system_clock::now();
                dirty_ = true;
                log_.info(std::format("Calibrated: average colour error {:.1f}, was {:.1f}.", fitted.after.mean, fitted.before.mean));
            }
            else if (not calibration_.running())
            {
                log_.warning(std::format("Calibration: {}", calibration_.status()));
            }
        }
        if (looking_ and now - looked_at_ >= LOOK_EVERY)
        {
            looked_at_ = now;
            sighting_ = calibration_.look(*latest, display_.settings());
        }
        if (auto_tone_)
        {
            adjust_tone(*latest);
        }
        if (latest->width != display_.width() or latest->height != display_.height())
        {
            reference_.reset();
        }
        // A conversion still running skips this frame and keeps the previous image.
        bool const skipped = display_.converting() or plain_.converting();
        if (not skipped)
        {
            show(*latest);
        }
        readout_.clear();
        if (hover_)
        {
            auto const x = static_cast<uint32_t>(std::max(0.0, hover_->x));
            auto const y = static_cast<uint32_t>(std::max(0.0, hover_->y));
            readout_ = describe_pixel(*latest, x, y, scratch_);
            if (not readout_.empty())
            {
                readout_ = std::format("x {:4}  y {:4}   {}", x, y, readout_);
            }
        }
        bool const decoded = decoded_on_display(*latest);
        if (not decoded)
        {
            measure_histogram(*latest);
        }
        if (not calibration_.running())
        {
            adjust_exposure(*latest);
            adjust_white_balance(*latest);
        }
        if (not snapshot_folder_.empty() and not skipped and not display_.converting() and display_error_.empty())
        {
            write_snapshot(*latest);
        }
        if (not skipped and (display_.converting() or plain_.converting()))
        {
            held_ = latest->buffer;
            if (not stalled_)
            {
                stalled_ = true;
                log_.warning(std::format("Conversion slower than {} ms: frames are skipped until it ends.",
                                         std::chrono::duration_cast<std::chrono::milliseconds>(SHOW_WAIT).count()));
            }
        }
        else
        {
            stream->queue(latest->buffer);
            if (not skipped)
            {
                stalled_ = false;
            }
        }
        if (decoded)
        {
            measure_shown(*latest);
        }
    }

    // The OBSBOT Meet SE can send incomplete frames after a mode change. Keep the last good image.
    void Session::show(Frame const& frame)
    {
        auto shown = display_.show(frame);
        display_error_.clear();
        if (not shown)
        {
            display_error_ = shown.error();
            log_.error(std::format("frame {} not shown: {}", frame.block_id, shown.error()));
        }
        if (compare_)
        {
            plain_.set_black_level(display_.black_level());
            plain_.set_white_level(display_.white_level());
            plain_.set_gamma(display_.gamma());
            plain_.set_srgb(display_.srgb());
            plain_.set_detail(display_.detail());
            plain_.set_mirror(display_.mirror_x(), display_.mirror_y());
            plain_.set_depth_range(display_.depth_near(), display_.depth_far());
            if (auto plain = plain_.show(frame); not plain)
            {
                log_.error(std::format("frame {} not shown: {}", frame.block_id, plain.error()));
            }
        }
    }

    void Session::finish_showing(Stream& stream)
    {
        if (not held_)
        {
            return;
        }
        if (auto done = display_.finish(0ns); not done)
        {
            display_error_ = done.error();
            log_.error(std::format("frame not shown: {}", done.error()));
        }
        if (auto done = plain_.finish(0ns); not done)
        {
            log_.error(std::format("frame not shown: {}", done.error()));
        }
        if (display_.converting() or plain_.converting())
        {
            return;
        }
        stream.queue(*held_);
        held_.reset();
    }

    template<typename T, typename U>
    bool Session::read(genapi::Node const& node, result<T> const& value, U& into)
    {
        if (not value)
        {
            log_.error(std::format("{}: {}", node.name(), value.error().message()));
            return false;
        }
        into = U{*value};
        return true;
    }

    void Session::report(genapi::Node const& node, result<void> const& written)
    {
        if (not written)
        {
            log_.error(std::format("{}: {}", node.name(), written.error().message()));
            return;
        }
        dirty_ = true;
    }

    Feature const& Session::find(std::string_view name) const
    {
        return features_[index_of(name)];
    }

    Feature& Session::feature(std::string_view name)
    {
        return features_[index_of(name)];
    }

    void Session::refresh(Feature& feature)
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

    void Session::refresh_all()
    {
        ++refreshes_;
        for (Feature& feature : features_)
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

    uint64_t Session::refreshes() const
    {
        return refreshes_;
    }

    int64_t Session::on_grid(Feature const& feature, int64_t value) const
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

    void Session::write(Feature& feature, double value)
    {
        if (needs_restart(feature))
        {
            restart_with(std::format("write {}", feature.node->name()), [this, &feature, value] { write(feature, value); });
            return;
        }
        if (auto* real = dynamic_cast<genapi::Float*>(feature.node))
        {
            report(*real, real->set(std::clamp(value, feature.real_min, feature.real_max)));
            refresh(feature);
        }
    }

    // Earlier writes may have changed the feature's limits.
    void Session::write(Feature& feature, int64_t value)
    {
        if (needs_restart(feature))
        {
            restart_with(std::format("write {}", feature.node->name()), [this, &feature, value] { write(feature, value); });
            return;
        }
        refresh(feature);
        auto* node = dynamic_cast<genapi::Integer*>(feature.node);
        if (node == nullptr or not feature.writable)
        {
            return;
        }
        report(*node, node->set(on_grid(feature, value)));
        refresh(feature);
    }

    void Session::write(Feature& feature, bool value)
    {
        if (needs_restart(feature))
        {
            restart_with(std::format("write {}", feature.node->name()), [this, &feature, value] { write(feature, value); });
            return;
        }
        if (auto* boolean = dynamic_cast<genapi::Boolean*>(feature.node))
        {
            report(*boolean, boolean->set(value));
            refresh_all();
        }
    }

    void Session::write(Feature& feature, std::string const& entry)
    {
        if (needs_restart(feature))
        {
            restart_with(std::format("write {}", feature.node->name()), [this, &feature, entry] { write(feature, entry); });
            return;
        }
        if (auto* enumeration = dynamic_cast<genapi::Enumeration*>(feature.node))
        {
            report(*enumeration, enumeration->set(entry));
            refresh_all();
        }
    }

    void Session::set_resolution(int64_t width, int64_t height)
    {
        if (locked())
        {
            restart_with(std::format("set {} x {}", width, height), [this, width, height] { set_resolution(width, height); });
            return;
        }
        Feature& offset_x = feature("OffsetX");
        Feature& offset_y = feature("OffsetY");
        int64_t sensor_width = feature("Width").integer_max;
        int64_t sensor_height = feature("Height").integer_max;
        if (feature("WidthMax").readable and feature("HeightMax").readable)
        {
            sensor_width = feature("WidthMax").integer;
            sensor_height = feature("HeightMax").integer;
        }
        // Even crop offsets preserve the reported Bayer pattern.
        write(offset_x, int64_t{0});
        write(offset_y, int64_t{0});
        write(feature("Width"), width);
        write(feature("Height"), height);
        write(offset_x, (sensor_width - width) / 4 * 2);
        write(offset_y, (sensor_height - height) / 4 * 2);
        refresh_all();
    }

    result<void> Session::write_text(std::string_view name, std::string_view text)
    {
        auto written = genapi::set_from_text(features(), name, text);
        if (not written)
        {
            log_.error(std::format("{}: {}", name, written.error().message()));
            return written;
        }
        dirty_ = true;
        refresh_all();
        return written;
    }

    void Session::changed()
    {
        dirty_ = true;
        refresh_all();
    }

    Owner Session::exposure_owner() const
    {
        Feature const& automatic = find("ExposureAuto");
        if (automatic.readable and automatic.entry != "Off")
        {
            return Owner::camera;
        }
        if (auto_exposure_)
        {
            return Owner::kickcam;
        }
        return Owner::off;
    }

    void Session::set_exposure_owner(Owner owner)
    {
        Feature& automatic = feature("ExposureAuto");
        std::string wanted = "Off";
        if (owner == Owner::camera)
        {
            wanted = "Continuous";
        }
        if (automatic.writable and automatic.entry != wanted)
        {
            write(automatic, wanted);
        }
        auto_exposure_ = owner == Owner::kickcam;
        exposure_auto_.damping = {};
        refresh_all();
    }

    Owner Session::balance_owner() const
    {
        Feature const& automatic = find("BalanceWhiteAuto");
        if (automatic.readable and automatic.entry != "Off")
        {
            return Owner::camera;
        }
        if (auto_white_balance_)
        {
            return Owner::kickcam;
        }
        return Owner::off;
    }

    void Session::set_balance_owner(Owner owner)
    {
        Feature& automatic = feature("BalanceWhiteAuto");
        std::string wanted = "Off";
        if (owner == Owner::camera)
        {
            wanted = "Continuous";
        }
        if (automatic.writable and automatic.entry != wanted)
        {
            write(automatic, wanted);
        }
        auto_white_balance_ = owner == Owner::kickcam;
        balance_auto_.damping = {};
        balance_steps_ = 0;
        balanced_ = Balanced::none;
        refresh_all();
    }

    bool Session::balance_adjustable() const
    {
        auto const& red = balance_[channel(Colour::red)];
        auto const& blue = balance_[channel(Colour::blue)];
        return red and red->writable and blue and blue->writable;
    }

    std::array<result<Reading>, 3> const& Session::balance() const
    {
        return balance_;
    }

    void Session::write_balance(Colour colour, double gain)
    {
        if (auto written = kickcam::write_balance(features(), colour, gain); not written)
        {
            log_.error(std::format("white balance: {}", written.error().message()));
        }
        else
        {
            dirty_ = true;
        }
        balance_[channel(colour)] = read_balance(features(), colour);
    }

    void Session::refresh_balance()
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
    void Session::balance_once()
    {
        if (balance_reference_)
        {
            for (Colour colour : COLOURS)
            {
                if (auto written = kickcam::write_balance(features(), colour, (*balance_reference_)[channel(colour)]); not written)
                {
                    log_.error(std::format("white balance: {}", written.error().message()));
                }
            }
            refresh_balance();
        }
        balance_auto_.damping = {};
        balance_auto_.settling.start();
        balance_steps_ = BALANCE_STEPS;
        balanced_ = Balanced::running;
    }

    bool Session::balancing_once() const
    {
        return balance_steps_ > 0;
    }

    Balanced Session::balanced_once() const
    {
        return balanced_;
    }

    BalanceOn Session::balance_on() const
    {
        return balance_on_;
    }

    void Session::set_balance_on(BalanceOn on)
    {
        balance_on_ = on;
        balance_overlay_.reset();
        balance_auto_.damping = {};
    }

    std::optional<processing::Region> const& Session::reference() const
    {
        return reference_;
    }

    std::size_t Session::grey_grid() const
    {
        return balance_auto_.zones.grid;
    }

    void Session::set_grey_grid(std::size_t grid)
    {
        balance_auto_.zones.grid = grid;
        balance_auto_.damping = {};
        balance_overlay_.reset();
    }

    std::optional<BalanceOverlay> const& Session::balance_overlay() const
    {
        return balance_overlay_;
    }

    void Session::set_reference(processing::Region region)
    {
        reference_ = region;
        balance_on_ = BalanceOn::area;
        balance_overlay_.reset();
        balance_auto_.damping = {};
    }

    void Session::adjust_exposure(Frame const& frame)
    {
        Feature& exposure = feature("ExposureTime");
        if (not auto_exposure_ or not exposure.writable or not exposure_auto_.settling.measure_frame())
        {
            return;
        }
        exposure_auto_.target = LINEAR_TARGET;
        if (auto format = processing::format_of(frame.pixel_format); format and gamma_encoded(format->layout))
        {
            exposure_auto_.target = ENCODED_TARGET;
        }
        auto level = exposure_level(frame, HIGHLIGHTS, exposure_auto_.target);
        if (not level)
        {
            return;
        }
        auto stepped = step_exposure(features(), exposure_auto_, *level, UNBOUNDED);
        if (not stepped)
        {
            log_.error(std::format("exposure: {}", stepped.error().message()));
            return;
        }
        if (*stepped)
        {
            dirty_ = true;
            refresh(exposure);
            refresh(feature("Gain"));
        }
    }

    void Session::adjust_white_balance(Frame const& frame)
    {
        bool const once = balance_steps_ > 0;
        auto end = [&](Balanced outcome)
        {
            balance_steps_ = 0;
            if (once)
            {
                balanced_ = outcome;
            }
        };
        processing::Region region{0, 0, frame.width, frame.height};
        if (balance_on_ == BalanceOn::area)
        {
            if (not reference_)
            {
                end(Balanced::no_sample);
                return;
            }
            region = *reference_;
        }
        if ((not auto_white_balance_ and not once) or not balance_adjustable() or not balance_auto_.settling.measure_frame())
        {
            return;
        }
        processing::Statistics statistics;
        auto measured = processing::crop(frame, region).and_then([&](Frame const& patch)
        {
            return processing::accumulate(patch, 0.0f, 1.0f, 0, patch.height, statistics);
        });
        if (not measured)
        {
            end(Balanced::no_sample);
            return;
        }
        std::array<float, 3> const one{1.0f, 1.0f, 1.0f};
        BalanceOverlay overlay{balance_on_, frame.width, frame.height, balance_auto_.zones.grid, {}, false, {}, region};
        result<std::array<float, 3>> gains = make_unexpected(Errc::out_of_range);
        switch (balance_on_)
        {
            case BalanceOn::grey_areas:
            {
                if (auto map = processing::grey_map(statistics, one, balance_auto_.zones))
                {
                    overlay.grey = map->grey;
                    overlay.enough = map->enough;
                }
                gains = processing::grey_world(statistics, one, balance_auto_.zones);
                break;
            }
            case BalanceOn::shades_of_grey:
            {
                overlay.weight = weights(statistics.powers);
                gains = processing::shades_of_grey(statistics, one);
                break;
            }
            case BalanceOn::grey_edge:
            {
                overlay.weight = weights(statistics.edges);
                gains = processing::grey_edge(statistics, one);
                break;
            }
            case BalanceOn::area:
            {
                gains = processing::grey_world(statistics, one, balance_auto_.zones);
                break;
            }
        }
        if (not gains)
        {
            end(Balanced::no_estimate);
            return;
        }
        balance_overlay_ = overlay;
        auto stepped = step_white_balance(features(), balance_auto_, *gains);
        if (not stepped)
        {
            log_.error(std::format("white balance: {}", stepped.error().message()));
        }
        if (once)
        {
            --balance_steps_;
            if (balance_steps_ == 0)
            {
                balanced_ = Balanced::limit;
            }
        }
        if (stepped and not *stepped)
        {
            end(Balanced::settled);
            return;
        }
        dirty_ = true;
        refresh_balance();
    }

    void Session::adjust_tone(Frame const& frame)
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

    void Session::measure_histogram(Frame const& frame)
    {
        ++histogram_frames_;
        if (histogram_frames_ % HISTOGRAM_EVERY != 0)
        {
            return;
        }
        Frame area = frame;
        if (histogram_area_)
        {
            auto cropped = processing::crop(frame, *histogram_area_);
            if (cropped)
            {
                area = *cropped;
            }
        }
        histogram_decoded_ = false;
        tally(area);
    }

    // The display already decoded or converted the frame into its texture: the sample requested a few frames ago
    // measures that, as drawn, without holding the frame's buffer.
    void Session::measure_shown(Frame const& frame)
    {
        ++histogram_frames_;
        if (histogram_frames_ % HISTOGRAM_EVERY != 0)
        {
            return;
        }
        processing::Region const sampled = display_.take_sample(shown_);
        if (sampled.width != 0 and sampled.height != 0)
        {
            Frame area = frame;
            area.buffer = shown_;
            area.size = shown_.size();
            area.pixel_format = pfnc::RGB8;
            area.width = sampled.width;
            area.height = sampled.height;
            area.padding_x = 0;
            area.padding_y = 0;
            histogram_decoded_ = true;
            tally(area);
        }
        if (display_error_.empty())
        {
            processing::Region wanted{0, 0, frame.width, frame.height};
            if (histogram_area_)
            {
                wanted = *histogram_area_;
            }
            display_.request_sample(wanted);
        }
    }

    void Session::tally(Frame const& area)
    {
        processing::Statistics statistics;
        if (not processing::accumulate(area, 0.0f, 1.0f, 0, area.height, statistics))
        {
            histogram_ = {};
            channel_histograms_ = {};
            colour_histogram_ = false;
            clipped_ = 0.0f;
            histogram_measured_ = false;
            return;
        }
        uint64_t total = 0;
        for (uint64_t cells : statistics.bin_cells)
        {
            total += cells;
        }
        if (total == 0)
        {
            return;
        }
        for (std::size_t bin = 0; bin < processing::BINS; ++bin)
        {
            histogram_[bin] = static_cast<float>(static_cast<double>(statistics.bin_cells[bin]) / static_cast<double>(total));
        }
        colour_histogram_ = false;
        for (std::size_t channel = 0; channel < 3; ++channel)
        {
            uint64_t cells = 0;
            for (uint64_t count : statistics.channel_cells[channel])
            {
                cells += count;
            }
            colour_histogram_ = colour_histogram_ or cells > 0;
            for (std::size_t bin = 0; bin < processing::BINS; ++bin)
            {
                channel_histograms_[channel][bin]
                    = static_cast<float>(static_cast<double>(statistics.channel_cells[channel][bin]) / static_cast<double>(total));
            }
        }
        clipped_ = histogram_.back();
        histogram_measured_ = true;
    }

    std::optional<processing::Layout> Session::layout() const
    {
        if (not last_frame_)
        {
            return std::nullopt;
        }
        auto format = processing::format_of(last_frame_->pixel_format);
        if (not format)
        {
            return std::nullopt;
        }
        return format->layout;
    }

    bool Session::auto_levels() const
    {
        return auto_tone_;
    }

    void Session::set_auto_levels(bool on)
    {
        auto_tone_ = on;
    }

    double Session::metres_per_unit() const
    {
        return metres_per_unit_;
    }

    double Session::metres_offset() const
    {
        return metres_offset_;
    }

    Display& Session::display()
    {
        return display_;
    }

    void Session::set_compare(bool on)
    {
        compare_ = on;
    }

    Calibration& Session::calibration()
    {
        return calibration_;
    }

    Colour3 Session::colour() const
    {
        processing::Settings const& settings = display_.settings();
        return {settings.gains, settings.matrix, settings.black_offsets};
    }

    void Session::set_colour(Colour3 const& colour)
    {
        display_.set_colour(colour.gains, colour.matrix, colour.black_offsets);
    }

    void Session::start_measuring()
    {
        colour_before_ = colour();
        fitted_ = false;
        calibration_.start(display_.settings());
    }

    bool Session::measuring() const
    {
        return calibration_.running();
    }

    void Session::cancel_measuring()
    {
        calibration_.cancel();
    }

    bool Session::take_fitted()
    {
        return std::exchange(fitted_, false);
    }

    void Session::discard_fit()
    {
        set_colour(colour_before_);
        colour_from_fit_ = false;
        dirty_ = true;
        log_.info("Calibration discarded: colours are as before.");
    }

    bool Session::calibrated() const
    {
        return colour() != Colour3{};
    }

    bool Session::colour_from_fit() const
    {
        return colour_from_fit_;
    }

    std::chrono::system_clock::time_point Session::fitted_at() const
    {
        return fitted_at_;
    }

    void Session::reset_colour()
    {
        undo_ = colour();
        set_colour({});
        dirty_ = true;
        log_.info("Colour reset to neutral.");
    }

    bool Session::can_undo_reset() const
    {
        return undo_.has_value() and not calibrated();
    }

    void Session::undo_reset()
    {
        if (undo_)
        {
            set_colour(*undo_);
            undo_.reset();
            dirty_ = true;
            log_.info("Colour calibration restored.");
        }
    }

    void Session::set_looking(bool on)
    {
        if (on and not looking_)
        {
            sighting_.reset();
        }
        looking_ = on;
    }

    std::optional<result<Sighting>> const& Session::sighting() const
    {
        return sighting_;
    }

    Flow Session::flow() const
    {
        if (lost_)
        {
            return Flow::lost;
        }
        if (not streaming())
        {
            return Flow::stopped;
        }
        if (not frame_at_)
        {
            return Flow::waiting;
        }
        if (not display_error_.empty())
        {
            return Flow::not_shown;
        }
        Feature const& trigger = find("TriggerMode");
        bool const triggered = trigger.readable and trigger.entry == "On";
        if (not triggered and steady_clock::now() - *frame_at_ > stall())
        {
            return Flow::stalled;
        }
        return Flow::flowing;
    }

    double Session::frame_age() const
    {
        if (not frame_at_)
        {
            return 0.0;
        }
        return std::chrono::duration<double>(steady_clock::now() - *frame_at_).count();
    }

    std::chrono::duration<double> Session::stall() const
    {
        double seconds = 1.0;
        Feature const& exposure = find("ExposureTime");
        if (exposure.readable)
        {
            seconds = std::max(seconds, 2.0 * exposure.real / 1e6);
        }
        Feature const& rate = find("AcquisitionFrameRate");
        if (rate.readable and rate.real > 0.0)
        {
            seconds = std::max(seconds, 2.0 / rate.real);
        }
        return std::chrono::duration<double>{seconds};
    }

    std::string const& Session::display_error() const
    {
        return display_error_;
    }

    double Session::fps() const
    {
        if (not acquiring_)
        {
            return 0.0;
        }
        return fps_;
    }

    double Session::megabytes_per_second() const
    {
        if (not last_frame_)
        {
            return 0.0;
        }
        return fps() * static_cast<double>(last_frame_->size) / 1e6;
    }

    std::string const& Session::health() const
    {
        return health_;
    }

    StreamStatus Session::counters() const
    {
        StreamStatus since = status_;
        since.frames_complete -= counted_from_.frames_complete;
        since.frames_missing_packets -= counted_from_.frames_missing_packets;
        since.frames_too_large -= counted_from_.frames_too_large;
        since.frames_aborted -= counted_from_.frames_aborted;
        since.frames_dropped -= counted_from_.frames_dropped;
        since.frames_missed -= counted_from_.frames_missed;
        return since;
    }

    StreamStatus const& Session::status() const
    {
        return status_;
    }

    void Session::reset_counters()
    {
        counted_from_ = status_;
    }

    std::deque<float> const& Session::fps_history() const
    {
        return fps_history_;
    }

    std::optional<Frame> const& Session::last_frame() const
    {
        return last_frame_;
    }

    int& Session::wanted_packet_size()
    {
        return wanted_packet_size_;
    }

    void Session::apply_packet_size()
    {
        launch_.options.gev_stream.packet_size = static_cast<uint16_t>(std::clamp(wanted_packet_size_, 576, 65535));
        launch_.start = acquiring_;
        launch_.colour = colour();
        launch_.carried = ParameterFile{file_, dirty_, saved_at_, loaded_, partial_load_, baseline_};
        next_ = Next::reopen;
    }

    void Session::set_hover(std::optional<processing::Point> at)
    {
        hover_ = at;
    }

    void Session::set_histogram_area(std::optional<processing::Region> area)
    {
        histogram_area_ = area;
    }

    bool Session::histogram_of_area() const
    {
        return histogram_area_.has_value();
    }

    std::string const& Session::readout() const
    {
        return readout_;
    }

    std::array<float, processing::BINS> const& Session::histogram() const
    {
        return histogram_;
    }

    float Session::clipped() const
    {
        return clipped_;
    }

    std::array<std::array<float, processing::BINS>, 3> const& Session::channel_histograms() const
    {
        return channel_histograms_;
    }

    bool Session::colour_histogram() const
    {
        return colour_histogram_;
    }

    bool Session::histogram_decoded() const
    {
        return histogram_decoded_;
    }

    bool Session::histogram_measured() const
    {
        return histogram_measured_;
    }

    void Session::snapshot(std::string folder)
    {
        snapshot_folder_ = std::move(folder);
    }

    bool Session::snapshot_pending() const
    {
        return not snapshot_folder_.empty();
    }

    void Session::write_snapshot(Frame const& frame)
    {
        std::filesystem::path const folder{std::exchange(snapshot_folder_, {})};
        std::string stem = std::format("{}-{}", name_, frame.block_id);
        for (char& c : stem)
        {
            bool const kept = std::isalnum(static_cast<unsigned char>(c)) != 0 or c == '-' or c == '_' or c == '.';
            if (not kept)
            {
                c = '_';
            }
        }
        std::filesystem::path const raw = folder / (stem + "-raw.bin");
        std::filesystem::path const sidecar = folder / (stem + "-raw.txt");
        std::filesystem::path const displayed = folder / (stem + "-displayed.ppm");

        std::ofstream bytes(raw, std::ios::binary);
        bytes.write(reinterpret_cast<char const*>(frame.buffer.data()), static_cast<std::streamsize>(frame.size));
        bytes.close();
        if (not bytes)
        {
            log_.error(std::format("Snapshot: cannot write {}", raw.string()));
            return;
        }

        std::string stride = "-";
        if (auto format = processing::format_of(frame.pixel_format); format and format->layout != processing::Layout::jpeg)
        {
            stride = std::format("{}", processing::line_bytes(*format, frame.width) + frame.padding_x);
        }
        std::string text = std::format("# KickCam snapshot of {}\n# PixelFormat 0x{:08X}\n# Width {}\n# Height {}\n# Stride {}\n"
                                       "# PaddingY {}\n# Bytes {}\n# FrameID {}\n# DeviceTimestamp {} ns\n# Taken {:%FT%TZ}\n",
                                       name_, frame.pixel_format, frame.width, frame.height, stride, frame.padding_y, frame.size,
                                       frame.block_id, frame.device_timestamp.count(),
                                       std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
        ParameterSnapshot snapshot = parameters();
        for (Error const& error : snapshot.errors)
        {
            text += std::format("# not read: {}\n", error.message());
        }
        std::vector<Setting> all = std::move(snapshot.settings);
        std::vector<Setting> const colour_lines = colour_settings(display_.settings());
        all.insert(all.end(), colour_lines.begin(), colour_lines.end());
        text += format_settings(all);
        std::ofstream settings(sidecar);
        settings << text;
        settings.close();
        if (not settings)
        {
            log_.error(std::format("Snapshot: cannot write {}", sidecar.string()));
        }

        std::vector<uint8_t> rgb;
        processing::Region const read = display_.read({0, 0, display_.width(), display_.height()}, rgb);
        std::ofstream image(displayed, std::ios::binary);
        image << std::format("P6\n{} {}\n255\n", read.width, read.height);
        image.write(reinterpret_cast<char const*>(rgb.data()), static_cast<std::streamsize>(rgb.size()));
        image.close();
        if (read.width == 0 or not image)
        {
            log_.error(std::format("Snapshot: cannot write {}", displayed.string()));
        }
        log_.info(std::format("Snapshot of frame {}: {}, {}, {}", frame.block_id, raw.string(), sidecar.string(), displayed.string()));
    }

    std::string const& Session::file() const
    {
        return file_;
    }

    void Session::set_file(std::string path)
    {
        file_ = std::move(path);
    }

    // While streaming, the locked features read as the values remembered at the start; the others as they are.
    ParameterSnapshot Session::parameters()
    {
        ParameterSnapshot snapshot = read_parameters(features());
        if (not locked())
        {
            return snapshot;
        }
        std::vector<Setting> const& current = snapshot.settings;
        std::vector<Setting> merged = remembered_;
        for (Setting& setting : merged)
        {
            auto const now = std::ranges::find(current, setting.feature, &Setting::feature);
            if (now != current.end())
            {
                setting.value = now->value;
            }
        }
        for (Setting const& setting : current)
        {
            if (std::ranges::find(merged, setting.feature, &Setting::feature) == merged.end())
            {
                merged.push_back(setting);
            }
        }
        snapshot.settings = std::move(merged);
        return snapshot;
    }

    bool Session::save()
    {
        ParameterSnapshot snapshot = parameters();
        if (not snapshot.errors.empty())
        {
            log_.error(std::format("Not saved, {} unchanged: {}", file_, snapshot.errors.front().message()));
            return false;
        }
        std::vector<Setting> camera = std::move(snapshot.settings);
        std::size_t const count = camera.size();
        std::vector<Setting> all = camera;
        std::vector<Setting> const colour_lines = colour_settings(display_.settings());
        all.insert(all.end(), colour_lines.begin(), colour_lines.end());
        // Through a sibling: a failed write keeps the previous file.
        std::string const temporary = file_ + ".tmp";
        std::ofstream out(temporary);
        out << format_settings(all);
        out.close();
        std::error_code replaced;
        if (out)
        {
            std::filesystem::rename(temporary, file_, replaced);
        }
        if (not out or replaced)
        {
            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
            log_.error(std::format("{}: cannot write, the file is unchanged", file_));
            return false;
        }
        std::string text = std::format("Saved {} parameters", count);
        if (not colour_lines.empty())
        {
            text += " and the colour calibration";
        }
        text += std::format(" to {}.", file_);
        if (locked())
        {
            text += " Values locked while streaming are those read at Start.";
        }
        log_.info(std::move(text));
        dirty_ = false;
        saved_at_ = std::chrono::system_clock::now();
        loaded_ = false;
        partial_load_.reset();
        baseline_ = std::move(camera);
        return true;
    }

    result<PendingLoad> Session::prepare_load(std::string const& path)
    {
        std::ifstream in(path);
        if (not in)
        {
            return make_unexpected(Errc::not_readable, std::format("{}: cannot read", path));
        }
        std::string const text{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
        auto parsed = parse_settings(text);
        if (not parsed)
        {
            return make_unexpected(Errc::invalid_value, std::format("{}: {}", path, explain(parsed.error())));
        }
        std::vector<Setting> checked = *parsed;
        processing::Settings colour = display_.settings();
        if (auto taken = take_colour(checked, colour); not taken)
        {
            return make_unexpected(Errc::invalid_value, std::format("{}: {}", path, explain(taken.error())));
        }
        std::vector<Setting> now = parameters().settings;
        std::vector<Setting> const colour_lines = colour_settings(display_.settings());
        now.insert(now.end(), colour_lines.begin(), colour_lines.end());
        PendingLoad pending{path, std::move(*parsed), {}};
        pending.differences = differences(now, pending.settings, [this](std::string_view name)
        {
            if (name.starts_with("KickCam.") or features().get<genapi::Float>(name) != nullptr)
            {
                return Kind::real;
            }
            if (features().get<genapi::Integer>(name) != nullptr)
            {
                return Kind::integer;
            }
            return Kind::text;
        });
        return pending;
    }

    void Session::load(PendingLoad pending)
    {
        restart_with("load", [this, pending = std::move(pending)] { apply(pending); });
    }

    void Session::apply(PendingLoad const& pending)
    {
        std::vector<Setting> settings = pending.settings;
        std::size_t const total = settings.size();
        processing::Settings colour = display_.settings();
        if (auto taken = take_colour(settings, colour); not taken)
        {
            log_.error(std::format("{}: {}", pending.path, explain(taken.error())));
            return;
        }
        std::vector<Error> const errors = write_parameters(features(), settings);
        for (Error const& error : errors)
        {
            log_.error(std::format("{}: {}", pending.path, error.message()));
        }
        std::string text = std::format("Loaded {} of {} parameters", settings.size() - errors.size(), settings.size());
        if (settings.size() < total)
        {
            set_colour({colour.gains, colour.matrix, colour.black_offsets});
            colour_from_fit_ = false;
            undo_.reset();
            text += " and the colour calibration";
        }
        text += std::format(" from {}.", pending.path);
        file_ = pending.path;
        partial_load_.reset();
        if (errors.empty())
        {
            log_.info(std::move(text));
            dirty_ = false;
            saved_at_ = std::chrono::system_clock::now();
            loaded_ = true;
        }
        else
        {
            PartialLoad partial{settings.size() - errors.size(), settings.size(), {}};
            for (Error const& error : errors)
            {
                partial.failed.push_back(error.message());
            }
            log_.warning(std::format("{} {} failed: the camera differs from the file.", text, errors.size()));
            partial_load_ = std::move(partial);
            dirty_ = true;
        }
        refresh_all();
        baseline_ = read_parameters(features()).settings;
    }

    bool Session::dirty() const
    {
        return dirty_;
    }

    std::optional<std::chrono::system_clock::time_point> const& Session::saved_at() const
    {
        return saved_at_;
    }

    bool Session::loaded() const
    {
        return loaded_;
    }

    std::optional<PartialLoad> const& Session::partial_load() const
    {
        return partial_load_;
    }

    std::vector<Setting> const& Session::baseline() const
    {
        return baseline_;
    }
}
