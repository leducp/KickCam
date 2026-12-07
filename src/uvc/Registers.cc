#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <format>
#include <limits>
#include <ranges>
#include <tuple>

#include "kickcam/Error.h"
#include "uvc/Registers.h"

namespace kickcam::uvc
{
    namespace
    {
        constexpr genapi::Access RO = genapi::Access::RO;
        constexpr Visibility BEGINNER = Visibility::beginner;
        constexpr Visibility EXPERT = Visibility::expert;

        // Room for the features that are neither a control nor a size, those of a backend built on uvc included.
        constexpr std::size_t OTHERS = 64;

        double rate_of(Interval interval)
        {
            if (interval.numerator == 0)
            {
                return 0.0;
            }
            return static_cast<double>(interval.denominator) / interval.numerator;
        }

        FrameSize const* find_size(Format const& format, uint32_t width, uint32_t height)
        {
            for (FrameSize const& size : format.sizes)
            {
                if (size.width == width and size.height == height)
                {
                    return &size;
                }
            }
            return nullptr;
        }
    }

    std::error_code map(std::error_code error, Errc denied)
    {
        if (error.category() == error_category())
        {
            return error;
        }
        if (error == std::errc::result_out_of_range or error == std::errc::invalid_argument)
        {
            return Errc::out_of_range;
        }
        if (error == std::errc::permission_denied)
        {
            return denied;
        }
        if (error == std::errc::no_such_device)
        {
            return Errc::device_lost;
        }
        // uvcvideo answers EBUSY while another application streams.
        if (error == std::errc::device_or_resource_busy)
        {
            return Errc::access_denied;
        }
        return Errc::device_error;
    }

    std::vector<std::size_t> selectable_formats(Model const& model)
    {
        std::vector<std::size_t> indexes;
        for (std::size_t i = 0; i < model.formats.size(); ++i)
        {
            Format const& format = model.formats[i];
            if (format.pixel_format == 0 or format.sizes.empty())
            {
                continue;
            }
            bool const listed = std::ranges::any_of(indexes, [&](std::size_t index)
            {
                return model.formats[index].pixel_format == format.pixel_format;
            });
            if (not listed)
            {
                indexes.push_back(i);
            }
        }
        return indexes;
    }

    std::vector<Size> frame_sizes(Model const& model)
    {
        std::vector<Size> sizes;
        for (std::size_t index : selectable_formats(model))
        {
            for (FrameSize const& size : model.formats[index].sizes)
            {
                sizes.push_back({size.width, size.height});
            }
        }
        std::ranges::sort(sizes);
        auto const duplicates = std::ranges::unique(sizes);
        sizes.erase(duplicates.begin(), duplicates.end());
        return sizes;
    }

    bool fits(Model const& model)
    {
        std::vector<Size> const sizes = frame_sizes(model);
        return model.controls.size() + sizes.size() + OTHERS <= FEATURES_MAX
               and std::ranges::all_of(sizes, [](Size size) { return size.width <= 0xFFFF and size.height <= 0xFFFF; });
    }

    Registers::Registers(Model model, Backend& backend)
        : VirtualDevice{"Uvc"}
        , model_{std::move(model)}
        , backend_{backend}
        , formats_{selectable_formats(model_)}
        , sizes_{frame_sizes(model_)}
    {
        assert(fits(model_));
        DeviceInfo const& info = model_.info;
        for (auto const& [name, value, visibility] : {std::tuple{"DeviceVendorName", info.vendor, BEGINNER}, {"DeviceModelName", info.model, BEGINNER},
                                                      {"DeviceVersion", info.version, BEGINNER}, {"DeviceSerialNumber", info.serial, EXPERT}})
        {
            add({.name = name, .kind = Kind::string, .category = "DeviceControl", .access = RO, .visibility = visibility, .constant = value});
        }

        for (auto const& [axis, width] : {std::pair{"Width", true}, {"Height", false}})
        {
            std::string const name = axis;
            add({.name = name, .kind = Kind::integer, .category = "ImageFormatControl", .stream_locked = true,
                 .p_min = "Uvc_" + name + "Min", .p_max = name + "Max", .inc = "1",
                 .get = [this, width]
                 {
                     return current().transform([width](Current const& now) -> int64_t
                    {
                        if (width)
                        {
                            return now.mode.width;
                        }
                        return now.mode.height;
                    });
                 },
                 .set = [this, width](int64_t value) { return set_axis(width, value); }});
        }
        for (auto const& [axis, width] : {std::pair{"Width", true}, {"Height", false}})
        {
            std::string const name = axis;
            add({.name = name + "Max", .kind = Kind::integer, .category = "ImageFormatControl", .access = RO, .visibility = EXPERT,
                 .get = [this, width] { return extent(width, true); }});
            add({.name = "Uvc_" + name + "Min", .kind = Kind::integer, .access = RO, .get = [this, width] { return extent(width, false); }});
        }

        std::vector<Entry> pixel_formats;
        for (std::size_t index : formats_)
        {
            uint32_t const value = model_.formats[index].pixel_format;
            pixel_formats.push_back({pixel_format_name(value), value});
        }
        add({.name = "PixelFormat", .kind = Kind::enumeration, .category = "ImageFormatControl", .stream_locked = true,
             .entries = std::move(pixel_formats),
             .get = [this]
             {
                 return current().transform([](Current const& now) -> int64_t
                {
                    if (now.format == nullptr)
                    {
                        return 0;
                    }
                    return now.format->pixel_format;
                });
             },
             .set = [this](int64_t value) { return set_pixel_format(value); }});

        std::vector<Entry> frame_sizes;
        for (std::size_t k = 0; k < sizes_.size(); ++k)
        {
            Size const size = sizes_[k];
            std::string const available = std::format("Uvc_FrameSize{}Available", k);
            frame_sizes.push_back({std::format("Size{}x{}", size.width, size.height), (int64_t{size.width} << 16) | size.height, "", available});
            add({.name = available, .kind = Kind::integer, .access = RO,
                 .get = [this, size]
                 {
                     return current().transform([size](Current const& now) -> int64_t
                    {
                        return now.format != nullptr and find_size(*now.format, size.width, size.height) != nullptr;
                    });
                 }});
        }
        add({.name = "FrameSize", .kind = Kind::enumeration, .category = "ImageFormatControl", .custom = true, .stream_locked = true,
             .entries = std::move(frame_sizes),
             .get = [this]
             {
                 return current().transform([](Current const& now) { return (int64_t{now.mode.width} << 16) | now.mode.height; });
             },
             .set = [this](int64_t value) { return set_size(value); }});

        add({.name = "AcquisitionMode", .kind = Kind::enumeration, .category = "AcquisitionControl", .entries = {{"Continuous", 0}},
             .constant = "0"});
        add({.name = "AcquisitionStart", .kind = Kind::command, .category = "AcquisitionControl", .access = genapi::Access::WO,
             .set = [this](int64_t) { return mapped(backend_.start(), Errc::not_writable); }});
        add({.name = "AcquisitionStop", .kind = Kind::command, .category = "AcquisitionControl", .access = genapi::Access::WO,
             .set = [this](int64_t) { return mapped(backend_.stop(), Errc::not_writable); }});
        add({.name = "AcquisitionFrameRate", .kind = Kind::floating, .category = "AcquisitionControl", .stream_locked = true,
             .p_min = "Uvc_AcquisitionFrameRateMin", .p_max = "Uvc_AcquisitionFrameRateMax", .unit = "Hz",
             .get_float = [this] { return current().transform([](Current const& now) { return rate_of(now.mode.interval); }); },
             .set_float = [this](double value) { return set_rate(value); }});
        add({.name = "Uvc_AcquisitionFrameRateMin", .kind = Kind::floating, .access = RO, .get_float = [this] { return rate_bound(false); }});
        add({.name = "Uvc_AcquisitionFrameRateMax", .kind = Kind::floating, .access = RO, .get_float = [this] { return rate_bound(true); }});

        add({.name = "PayloadSize", .kind = Kind::integer, .category = "TransportLayerControl", .access = RO, .visibility = EXPERT,
             .get = [this] { return mapped(backend_.payload_size(), Errc::not_readable).transform([](uint32_t size) { return int64_t{size}; }); }});
        add_params_lock([this] { return backend_.acquiring(); });

        add_controls(model_.controls, "UvcControl", backend_);
    }

    Model const& Registers::model() const
    {
        return model_;
    }

    result<Registers::Current> Registers::current()
    {
        auto mode = mapped(backend_.mode(), Errc::not_readable);
        if (not mode)
        {
            return std::unexpected(mode.error());
        }
        return Current{*mode, selectable(mode->native)};
    }

    result<bool> Registers::control_locked(Controls& io, std::size_t index, Meaning meaning)
    {
        auto locked = io.control_locked(index);
        if (not locked or *locked or not model_.gain_locked_by_auto_exposure or meaning != Meaning::gain)
        {
            return locked;
        }
        for (std::size_t i = 0; i < model_.controls.size(); ++i)
        {
            if (model_.controls[i].meaning == Meaning::exposure_auto)
            {
                return backend_.get_control(i).transform([](int64_t mode) { return mode != exposure_mode::MANUAL; });
            }
        }
        return false;
    }

    Format const* Registers::selectable(uint32_t native) const
    {
        for (std::size_t index : formats_)
        {
            if (model_.formats[index].native == native)
            {
                return &model_.formats[index];
            }
        }
        return nullptr;
    }

    result<int64_t> Registers::extent(bool width, bool largest)
    {
        auto now = current();
        if (not now)
        {
            return std::unexpected(now.error());
        }
        // Without a selectable format, the current size is the only one.
        std::vector<FrameSize> const only{{now->mode.width, now->mode.height, {}}};
        std::vector<FrameSize> const* sizes = &only;
        if (now->format != nullptr)
        {
            sizes = &now->format->sizes;
        }
        auto const [low, high] = std::ranges::minmax(*sizes | std::views::transform([width](FrameSize const& size) -> int64_t
        {
            if (width)
            {
                return size.width;
            }
            return size.height;
        }));
        if (largest)
        {
            return high;
        }
        return low;
    }

    result<double> Registers::rate_bound(bool fastest)
    {
        auto now = current();
        if (not now)
        {
            return std::unexpected(now.error());
        }
        double low = rate_of(now->mode.interval);
        double high = low;
        FrameSize const* size = nullptr;
        if (now->format != nullptr)
        {
            size = find_size(*now->format, now->mode.width, now->mode.height);
        }
        if (size != nullptr and not size->intervals.empty())
        {
            auto const [slowest, quickest] = std::ranges::minmax(size->intervals, {}, rate_of);
            low = rate_of(slowest);
            high = rate_of(quickest);
        }
        if (fastest)
        {
            return high;
        }
        return low;
    }

    result<void> Registers::set_pixel_format(int64_t value)
    {
        auto now = current();
        if (not now)
        {
            return std::unexpected(now.error());
        }
        Mode const& mode = now->mode;
        for (std::size_t index : formats_)
        {
            Format const& format = model_.formats[index];
            if (format.pixel_format != value)
            {
                continue;
            }
            // The same size, else the one with the closest area.
            uint64_t const area = uint64_t{mode.width} * mode.height;
            auto const distance = [area](FrameSize const& size)
            {
                uint64_t const other = uint64_t{size.width} * size.height;
                return std::max(area, other) - std::min(area, other);
            };
            FrameSize const* best = &format.sizes.front();
            for (FrameSize const& size : format.sizes)
            {
                if (distance(size) < distance(*best))
                {
                    best = &size;
                }
            }
            FrameSize const* same = find_size(format, mode.width, mode.height);
            if (same != nullptr)
            {
                best = same;
            }
            return set_mode(*now, format, *best, rate_of(mode.interval));
        }
        return make_unexpected(Errc::out_of_range);
    }

    result<void> Registers::set_axis(bool width, int64_t value)
    {
        auto now = current();
        if (not now)
        {
            return std::unexpected(now.error());
        }
        if (now->format == nullptr)
        {
            return make_unexpected(Errc::out_of_range);
        }
        Mode const& mode = now->mode;
        FrameSize const* best = nullptr;
        int64_t best_distance = std::numeric_limits<int64_t>::max();
        for (FrameSize const& size : now->format->sizes)
        {
            int64_t distance = std::abs(int64_t{size.height} - mode.height);
            uint32_t along = size.width;
            if (not width)
            {
                distance = std::abs(int64_t{size.width} - mode.width);
                along = size.height;
            }
            if (along == value and distance < best_distance)
            {
                best = &size;
                best_distance = distance;
            }
        }
        if (best == nullptr)
        {
            return make_unexpected(Errc::out_of_range);
        }
        return set_mode(*now, *now->format, *best, rate_of(mode.interval));
    }

    result<void> Registers::set_size(int64_t value)
    {
        auto now = current();
        if (not now)
        {
            return std::unexpected(now.error());
        }
        if (now->format == nullptr)
        {
            return make_unexpected(Errc::out_of_range);
        }
        FrameSize const* size = find_size(*now->format, static_cast<uint32_t>(value >> 16), static_cast<uint32_t>(value & 0xFFFF));
        if (size == nullptr)
        {
            return make_unexpected(Errc::out_of_range);
        }
        return set_mode(*now, *now->format, *size, rate_of(now->mode.interval));
    }

    result<void> Registers::set_rate(double rate)
    {
        auto now = current();
        if (not now)
        {
            return std::unexpected(now.error());
        }
        if (now->format == nullptr or not (rate > 0.0))
        {
            return make_unexpected(Errc::out_of_range);
        }
        FrameSize const* size = find_size(*now->format, now->mode.width, now->mode.height);
        if (size == nullptr)
        {
            return make_unexpected(Errc::out_of_range);
        }
        return set_mode(*now, *now->format, *size, rate);
    }

    result<void> Registers::set_mode(Current const& now, Format const& format, FrameSize const& size, double rate)
    {
        // A size without discrete intervals keeps the current one.
        Interval interval = now.mode.interval;
        if (not size.intervals.empty())
        {
            interval = *std::ranges::min_element(size.intervals, {}, [rate](Interval candidate)
            {
                return std::abs(rate_of(candidate) - rate);
            });
        }
        auto done = backend_.set_mode(Mode{format.native, size.width, size.height, interval});
        if (not done)
        {
            // V4L2 may have applied the format before refusing the interval.
            std::ignore = backend_.set_mode(now.mode);
        }
        return mapped(done, Errc::not_writable);
    }
}
