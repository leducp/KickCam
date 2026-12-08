#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <string_view>

#include "kickcam/bytes.h"
#include "realsense/XuControls.h"

namespace kickcam::realsense
{
    using uvc::Control;
    using uvc::ControlType;
    using uvc::Meaning;

    struct Feature
    {
        uint8_t selector;
        uint16_t size;
        std::string_view name;
        Meaning meaning;
        ControlType type;
        std::array<std::string_view, 3> labels; // a menu's entries, from index 0
    };

    namespace
    {
        constexpr uint8_t GET_SET_SUPPORTED = 0x03;

        // The D455 answers GET_CUR with EBUSY for about 100 ms after a SET_CUR.
        constexpr nanoseconds APPLY_TIME = 100ms;

        constexpr std::array<Feature, 7> FEATURES
        {{
            {selector::AUTO_EXPOSURE, 1, "Auto Exposure", Meaning::exposure_auto_bool, ControlType::boolean, {}},
            {selector::EXPOSURE, 4, "Exposure Time", Meaning::exposure_time_us, ControlType::integer, {}},
            {selector::AUTO_EXPOSURE_MODE, 1, "Exposure Auto Mode", Meaning::none, ControlType::menu, {"Regular", "Accelerated"}},
            {selector::EMITTER, 1, "Emitter Mode", Meaning::none, ControlType::menu, {"Off", "Laser", "Laser Auto"}},
            {selector::LASER_POWER, 2, "Laser Power", Meaning::none, ControlType::integer, {}},
            {selector::EMITTER_FREQUENCY, 2, "Emitter Frequency", Meaning::none, ControlType::menu, {"Freq 57kHz", "Freq 91kHz"}},
            {selector::THERMAL_COMPENSATION, 1, "Thermal Compensation", Meaning::none, ControlType::boolean, {}},
        }};

        // SETTABLE authorises the writes on its own; both tables must still agree.
        constexpr bool agree()
        {
            for (Settable const& entry : SETTABLE)
            {
                bool described = false;
                for (Feature const& feature : FEATURES)
                {
                    described = described or (feature.selector == entry.selector and feature.size == entry.size);
                    if (feature.selector == entry.selector and feature.size != entry.size)
                    {
                        return false;
                    }
                }
                if (not described)
                {
                    return false;
                }
            }
            return true;
        }
        static_assert(agree());

        // uvcvideo returns ENOENT for missing units or selectors, EINVAL or ERANGE for refused requests.
        bool unsupported(std::error_code error)
        {
            return error == std::errc::no_such_file_or_directory or error == std::errc::invalid_argument
                   or error == std::errc::result_out_of_range;
        }

        std::unexpected<std::error_code> failed(std::error_code error)
        {
            if (error == std::errc::no_such_device)
            {
                return make_unexpected(Errc::device_lost);
            }
            return std::unexpected(error);
        }
    }

    XuControls::XuControls(Xu& xu)
        : xu_{xu}
    {
    }

    result<void> XuControls::probe()
    {
        features_.clear();
        controls_.clear();
        for (Feature const& feature : FEATURES)
        {
            auto info = read(feature.selector, 1, request::GET_INFO);
            auto length = info.and_then([&](int64_t) { return read(feature.selector, 2, request::GET_LEN); });
            if (not length)
            {
                if (unsupported(length.error()))
                {
                    continue;
                }
                return failed(length.error());
            }
            if ((*info & GET_SET_SUPPORTED) != GET_SET_SUPPORTED or *length != feature.size)
            {
                continue;
            }

            Control control{std::string{feature.name}, feature.meaning, feature.type, 0, 1, 1, {}, false, false};
            if (feature.type != ControlType::boolean)
            {
                auto minimum = read(feature.selector, feature.size, request::GET_MIN);
                auto maximum = minimum.and_then([&](int64_t) { return read(feature.selector, feature.size, request::GET_MAX); });
                auto step = maximum.and_then([&](int64_t) { return read(feature.selector, feature.size, request::GET_RES); });
                if (not step)
                {
                    if (unsupported(step.error()))
                    {
                        continue;
                    }
                    return failed(step.error());
                }
                control.minimum = *minimum;
                control.maximum = *maximum;
                control.step = std::max<int64_t>(*step, 1);
            }
            if (feature.type == ControlType::menu)
            {
                int64_t const last = std::min<int64_t>(control.maximum, std::ssize(feature.labels) - 1);
                for (int64_t index = std::max<int64_t>(control.minimum, 0); index <= last; ++index)
                {
                    if (not feature.labels[index].empty())
                    {
                        control.entries.push_back({index, std::string{feature.labels[index]}, 0});
                    }
                }
            }
            features_.push_back(&feature);
            controls_.push_back(std::move(control));
        }
        return {};
    }

    std::vector<Control> const& XuControls::controls() const
    {
        return controls_;
    }

    result<int64_t> XuControls::read(uint8_t selector, uint16_t size, uint8_t request)
    {
        std::array<uint8_t, 4> bytes{};
        assert(size <= bytes.size());
        std::span<uint8_t> const data = std::span{bytes}.first(size);
        auto done = xu_.query(DEPTH_UNIT, selector, request, data);
        if (not done)
        {
            return std::unexpected(mapped(done.error()));
        }
        return static_cast<int64_t>(load<std::endian::little>(data));
    }

    std::size_t XuControls::find(uint8_t selector) const
    {
        auto const found = std::ranges::find(features_, selector, &Feature::selector);
        return static_cast<std::size_t>(found - features_.begin());
    }

    result<int64_t> XuControls::get_control(std::size_t index)
    {
        Feature const& feature = *features_[index];
        return read(feature.selector, feature.size, request::GET_CUR);
    }

    result<void> XuControls::set_control(std::size_t index, int64_t value)
    {
        Feature const& feature = *features_[index];
        bool const resumed = unconfirmed_ and unconfirmed_->index == index and unconfirmed_->value == value;
        if (not resumed)
        {
            Control const& control = controls_[index];
            bool const listed = std::ranges::any_of(control.entries, [&](uvc::MenuEntry const& entry) { return entry.index == value; });
            if (value < control.minimum or value > control.maximum or (value - control.minimum) % control.step != 0
                or (control.type == ControlType::menu and not listed))
            {
                return make_unexpected(Errc::out_of_range);
            }
            std::array<uint8_t, 4> bytes{};
            std::span<uint8_t> const data = std::span{bytes}.first(feature.size);
            store<std::endian::little>(data, static_cast<uint64_t>(value));
            unconfirmed_.reset();
            auto done = xu_.query(DEPTH_UNIT, feature.selector, request::SET_CUR, data);
            if (not done)
            {
                return std::unexpected(mapped(done.error()));
            }
            unconfirmed_ = Sent{index, value};
            ready_at_ = steady_clock::now() + APPLY_TIME;
        }

        auto applied = read(feature.selector, feature.size, request::GET_CUR);
        if (not applied and applied.error() == Errc::busy)
        {
            return std::unexpected(applied.error());
        }
        unconfirmed_.reset();
        if (not applied)
        {
            return std::unexpected(applied.error());
        }
        // On the D455, SET_CUR can succeed without changing emitter frequency or auto exposure mode while depth
        // streams.
        if (*applied != value)
        {
            return make_unexpected(Errc::locked);
        }
        return {};
    }

    steady_clock::time_point XuControls::ready_at() const
    {
        return ready_at_;
    }

    result<bool> XuControls::control_locked(std::size_t index)
    {
        uint8_t by = 0;
        int64_t locking = 0;
        switch (features_[index]->selector)
        {
            case selector::LASER_POWER: { by = selector::EMITTER; locking = 0; break; }
            case selector::EXPOSURE:    { by = selector::AUTO_EXPOSURE; locking = 1; break; }
            default:                    { return false; }
        }
        std::size_t const other = find(by);
        if (other == controls_.size())
        {
            return false;
        }
        return get_control(other).transform([&](int64_t value) { return value == locking; });
    }
}
