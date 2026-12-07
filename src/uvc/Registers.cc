#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <tuple>

#include "kickcam/Error.h"
#include "kickcam/bytes.h"
#include "uvc/Registers.h"

namespace kickcam::uvc
{
    namespace
    {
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

        template<typename T>
        result<T> mapped(result<T> done, Errc denied)
        {
            if (not done)
            {
                return std::unexpected(map(done.error(), denied));
            }
            return done;
        }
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
        return model.controls.size() <= (address::EXTENSION - address::CONTROL) / address::CONTROL_STRIDE
               and sizes.size() <= (address::CONTROL - address::FRAME_SIZE_AVAILABLE) / 4
               and std::ranges::all_of(sizes, [](Size size) { return size.width <= 0xFFFF and size.height <= 0xFFFF; });
    }

    Registers::Registers(Model model, Backend& backend)
        : model_{std::move(model)}
        , backend_{backend}
        , formats_{selectable_formats(model_)}
        , sizes_{frame_sizes(model_)}
    {
        assert(fits(model_));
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

    result<bool> Registers::control_locked(std::size_t index)
    {
        auto locked = backend_.control_locked(index);
        if (not locked or *locked or not model_.gain_locked_by_auto_exposure or model_.controls[index].meaning != Meaning::gain)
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

    std::size_t Registers::size_of(uint64_t address) const
    {
        if (address < address::FRAME_RATE)
        {
            if (address % 4 != 0)
            {
                return 0;
            }
            return 4;
        }
        if (address == address::FRAME_RATE or address == address::FRAME_RATE_MIN or address == address::FRAME_RATE_MAX)
        {
            return 8;
        }
        if (address >= address::FRAME_SIZE_AVAILABLE and address < address::FRAME_SIZE_AVAILABLE + 4 * sizes_.size())
        {
            if (address % 4 != 0)
            {
                return 0;
            }
            return 4;
        }
        if (address >= address::CONTROL and address < address::CONTROL + address::CONTROL_STRIDE * model_.controls.size())
        {
            uint64_t const offset = (address - address::CONTROL) % address::CONTROL_STRIDE;
            if (offset == address::CONTROL_LOCKED - address::CONTROL)
            {
                return 4;
            }
            if (offset != 0)
            {
                return 0;
            }
            if (model_.controls[(address - address::CONTROL) / address::CONTROL_STRIDE].type == ControlType::integer64)
            {
                return 8;
            }
            return 4;
        }
        return 0;
    }

    result<void> Registers::read(uint64_t address, std::span<uint8_t> data)
    {
        std::size_t const length = size_of(address);
        if (length == 0 or length != data.size())
        {
            return make_unexpected(Errc::invalid_address);
        }
        auto value = value_at(address);
        if (not value)
        {
            return std::unexpected(value.error());
        }
        store<std::endian::little>(data, *value);
        return {};
    }

    result<uint64_t> Registers::value_at(uint64_t address)
    {
        if (address >= address::CONTROL)
        {
            std::size_t const index = (address - address::CONTROL) / address::CONTROL_STRIDE;
            if ((address - address::CONTROL) % address::CONTROL_STRIDE == 0)
            {
                return mapped(backend_.get_control(index), Errc::not_readable).transform([](int64_t value)
                {
                    return static_cast<uint64_t>(value);
                });
            }
            return mapped(control_locked(index), Errc::not_readable).transform([](bool locked)
            {
                return uint64_t{locked};
            });
        }
        switch (address)
        {
            case address::PAYLOAD_SIZE:
            {
                return mapped(backend_.payload_size(), Errc::not_readable).transform([](uint32_t size) { return uint64_t{size}; });
            }
            case address::TL_PARAMS_LOCKED:
            {
                return uint64_t{backend_.acquiring()};
            }
            case address::ACQUISITION_START:
            case address::ACQUISITION_STOP:
            {
                return make_unexpected(Errc::not_readable);
            }
            default:
            {
                break;
            }
        }

        auto now = current();
        if (not now)
        {
            return std::unexpected(now.error());
        }
        Mode const& mode = now->mode;
        Format const* format = now->format;
        if (address >= address::FRAME_SIZE_AVAILABLE)
        {
            Size const size = sizes_[(address - address::FRAME_SIZE_AVAILABLE) / 4];
            return uint64_t{format != nullptr and find_size(*format, size.width, size.height) != nullptr};
        }
        if (address == address::FRAME_RATE_MIN or address == address::FRAME_RATE_MAX)
        {
            double low = rate_of(mode.interval);
            double high = low;
            FrameSize const* size = nullptr;
            if (format != nullptr)
            {
                size = find_size(*format, mode.width, mode.height);
            }
            if (size != nullptr and not size->intervals.empty())
            {
                auto const [slowest, fastest] = std::ranges::minmax(size->intervals, {}, rate_of);
                low = rate_of(slowest);
                high = rate_of(fastest);
            }
            if (address == address::FRAME_RATE_MIN)
            {
                return std::bit_cast<uint64_t>(low);
            }
            return std::bit_cast<uint64_t>(high);
        }

        // Without a selectable format, the current size is the only one.
        std::vector<FrameSize> const only{{mode.width, mode.height, {}}};
        std::vector<FrameSize> const* sizes = &only;
        if (format != nullptr)
        {
            sizes = &format->sizes;
        }
        auto const [narrowest, widest] = std::ranges::minmax(*sizes, {}, &FrameSize::width);
        auto const [lowest, highest] = std::ranges::minmax(*sizes, {}, &FrameSize::height);
        switch (address)
        {
            case address::PIXEL_FORMAT:
            {
                if (format == nullptr)
                {
                    return uint64_t{0};
                }
                return uint64_t{format->pixel_format};
            }
            case address::WIDTH:      { return uint64_t{mode.width}; }
            case address::HEIGHT:     { return uint64_t{mode.height}; }
            case address::WIDTH_MAX:  { return uint64_t{widest.width}; }
            case address::HEIGHT_MAX: { return uint64_t{highest.height}; }
            case address::WIDTH_MIN:  { return uint64_t{narrowest.width}; }
            case address::HEIGHT_MIN: { return uint64_t{lowest.height}; }
            case address::FRAME_SIZE: { return (uint64_t{mode.width} << 16) | mode.height; }
            case address::FRAME_RATE: { return std::bit_cast<uint64_t>(rate_of(mode.interval)); }
            default:                  { return make_unexpected(Errc::invalid_address); }
        }
    }

    result<void> Registers::write(uint64_t address, std::span<uint8_t const> data)
    {
        std::size_t const length = size_of(address);
        if (length == 0 or length != data.size())
        {
            return make_unexpected(Errc::invalid_address);
        }
        uint64_t const value = load<std::endian::little>(data);

        if (address >= address::CONTROL)
        {
            std::size_t const index = (address - address::CONTROL) / address::CONTROL_STRIDE;
            if ((address - address::CONTROL) % address::CONTROL_STRIDE != 0)
            {
                return make_unexpected(Errc::not_writable);
            }
            int64_t control = static_cast<int32_t>(static_cast<uint32_t>(value));
            if (model_.controls[index].type == ControlType::integer64)
            {
                control = static_cast<int64_t>(value);
            }
            else if (model_.controls[index].type == ControlType::bitmask)
            {
                control = static_cast<uint32_t>(value);
            }
            // EACCES: the device refuses the value in its current state, as the D455 colour gain under auto exposure.
            return mapped(backend_.set_control(index, control), Errc::locked);
        }
        switch (address)
        {
            case address::ACQUISITION_START: { return mapped(backend_.start(), Errc::not_writable); }
            case address::ACQUISITION_STOP:  { return mapped(backend_.stop(), Errc::not_writable); }
            case address::PIXEL_FORMAT:
            case address::WIDTH:
            case address::HEIGHT:
            case address::FRAME_SIZE:
            case address::FRAME_RATE:
            {
                break;
            }
            default:
            {
                return make_unexpected(Errc::not_writable);
            }
        }

        if (backend_.acquiring())
        {
            return make_unexpected(Errc::locked);
        }
        auto now = current();
        if (not now)
        {
            return std::unexpected(now.error());
        }
        Mode const& mode = now->mode;
        double const rate = rate_of(mode.interval);
        if (address == address::PIXEL_FORMAT)
        {
            for (std::size_t index : formats_)
            {
                Format const& format = model_.formats[index];
                if (format.pixel_format != value)
                {
                    continue;
                }
                // The same size, else the one with the closest area.
                int64_t const area = int64_t{mode.width} * mode.height;
                FrameSize const* best = &format.sizes.front();
                for (FrameSize const& size : format.sizes)
                {
                    if (std::abs(int64_t{size.width} * size.height - area) < std::abs(int64_t{best->width} * best->height - area))
                    {
                        best = &size;
                    }
                }
                FrameSize const* same = find_size(format, mode.width, mode.height);
                if (same != nullptr)
                {
                    best = same;
                }
                return set_mode(*now, format, *best, rate);
            }
            return make_unexpected(Errc::out_of_range);
        }

        Format const* format = now->format;
        if (format == nullptr)
        {
            return make_unexpected(Errc::out_of_range);
        }
        if (address == address::WIDTH or address == address::HEIGHT)
        {
            // Among the sizes of this width (height), the one whose height (width) is closest to the current one.
            bool const width = address == address::WIDTH;
            FrameSize const* best = nullptr;
            int64_t best_distance = std::numeric_limits<int64_t>::max();
            for (FrameSize const& size : format->sizes)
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
            return set_mode(*now, *format, *best, rate);
        }

        FrameSize const* size = find_size(*format, mode.width, mode.height);
        double wanted = rate;
        if (address == address::FRAME_SIZE)
        {
            size = find_size(*format, static_cast<uint32_t>(value >> 16), static_cast<uint32_t>(value & 0xFFFF));
        }
        else
        {
            wanted = std::bit_cast<double>(value);
            if (not (wanted > 0.0))
            {
                return make_unexpected(Errc::out_of_range);
            }
        }
        if (size == nullptr)
        {
            return make_unexpected(Errc::out_of_range);
        }
        return set_mode(*now, *format, *size, wanted);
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
