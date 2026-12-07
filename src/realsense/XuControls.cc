#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cstdint>
#include <string_view>
#include <thread>

#include "kickcam/bytes.h"
#include "kickcam/duration.h"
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
        uint8_t byte;                           // temperatures: where the reading is, its valid flag 2 bytes before
    };

    namespace
    {
        constexpr uint8_t GET_SUPPORTED = 0x01;
        constexpr uint8_t SET_SUPPORTED = 0x02;

        // The temperatures selector holds {projector valid, ASIC valid, projector C, ASIC C}, as int8 readings.
        constexpr std::array<Feature, 9> FEATURES
        {{
            {selector::AUTO_EXPOSURE, 1, "Auto Exposure", Meaning::exposure_auto_bool, ControlType::boolean, {}, 0},
            {selector::EXPOSURE, 4, "Exposure Time", Meaning::exposure_time_us, ControlType::integer, {}, 0},
            {selector::AUTO_EXPOSURE_MODE, 1, "Exposure Auto Mode", Meaning::none, ControlType::menu, {"Regular", "Accelerated"}, 0},
            {selector::EMITTER, 1, "Emitter Mode", Meaning::none, ControlType::menu, {"Off", "Laser", "Laser Auto"}, 0},
            {selector::LASER_POWER, 2, "Laser Power", Meaning::none, ControlType::integer, {}, 0},
            {selector::EMITTER_FREQUENCY, 2, "Emitter Frequency", Meaning::none, ControlType::menu, {"Freq 57kHz", "Freq 91kHz"}, 0},
            {selector::THERMAL_COMPENSATION, 1, "Thermal Compensation", Meaning::none, ControlType::boolean, {}, 0},
            {selector::TEMPERATURES, 4, "Asic Temperature", Meaning::none, ControlType::integer, {}, 3},
            {selector::TEMPERATURES, 4, "Projector Temperature", Meaning::none, ControlType::integer, {}, 2},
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

        constexpr nanoseconds APPLIED_TIMEOUT = 1s;
        constexpr nanoseconds POLL_PERIOD = 10ms;

        // The device answers EBUSY, through uvcvideo, while it applies a control.
        std::error_code mapped(std::error_code error)
        {
            if (error == std::errc::device_or_resource_busy)
            {
                return Errc::busy;
            }
            return error;
        }

        // uvcvideo answers ENOENT for a unit or selector the device lacks, EINVAL or ERANGE for a request it refuses.
        bool unsupported(std::error_code error)
        {
            return error == std::errc::no_such_file_or_directory or error == std::errc::invalid_argument
                   or error == std::errc::result_out_of_range;
        }

        bool settable(uint8_t selector)
        {
            return std::ranges::any_of(SETTABLE, [&](Settable const& entry) { return entry.selector == selector; });
        }
    }

    XuControls::XuControls(Xu& xu)
        : xu_{xu}
    {
        for (Feature const& feature : FEATURES)
        {
            uint8_t wanted = GET_SUPPORTED;
            if (settable(feature.selector))
            {
                wanted |= SET_SUPPORTED;
            }
            auto info = read(feature.selector, 1, request::GET_INFO);
            auto length = info.and_then([&](int64_t) { return read(feature.selector, 2, request::GET_LEN); });
            if (not length)
            {
                if (unsupported(length.error()))
                {
                    continue;
                }
                failure_ = length.error();
                return;
            }
            if ((*info & wanted) != wanted or *length != feature.size)
            {
                continue;
            }

            Control control{std::string{feature.name}, feature.meaning, feature.type, 0, 1, 1, {}, not settable(feature.selector), false};
            if (feature.selector == selector::TEMPERATURES)
            {
                control.minimum = INT8_MIN;
                control.maximum = INT8_MAX;
            }
            else if (feature.type != ControlType::boolean)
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
                    failure_ = step.error();
                    return;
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
    }

    result<void> XuControls::probed() const
    {
        if (failure_ == std::errc::no_such_device)
        {
            return make_unexpected(Errc::device_lost);
        }
        if (failure_)
        {
            return std::unexpected(failure_);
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

    result<int64_t> XuControls::get(std::size_t index)
    {
        Feature const& feature = *features_[index];
        auto value = read(feature.selector, feature.size, request::GET_CUR);
        if (not value or feature.selector != selector::TEMPERATURES)
        {
            return value;
        }
        if (((*value >> (8 * (feature.byte - 2))) & 0xFF) == 0)
        {
            return make_unexpected(Errc::not_available);
        }
        return int64_t{static_cast<int8_t>(*value >> (8 * feature.byte))};
    }

    result<void> XuControls::set(std::size_t index, int64_t value)
    {
        Feature const& feature = *features_[index];
        Control const& control = controls_[index];
        if (control.read_only)
        {
            return make_unexpected(Errc::not_writable);
        }
        bool const listed = std::ranges::any_of(control.entries, [&](uvc::MenuEntry const& entry) { return entry.index == value; });
        if (value < control.minimum or value > control.maximum or (value - control.minimum) % control.step != 0
            or (control.type == ControlType::menu and not listed))
        {
            return make_unexpected(Errc::out_of_range);
        }
        std::array<uint8_t, 4> bytes{};
        std::span<uint8_t> const data = std::span{bytes}.first(feature.size);
        store<std::endian::little>(data, static_cast<uint64_t>(value));
        auto done = xu_.query(DEPTH_UNIT, feature.selector, request::SET_CUR, data);
        if (not done)
        {
            return std::unexpected(mapped(done.error()));
        }

        // D455: GET_CUR answers busy until the device has applied an asynchronous control, about 100 ms later.
        auto const deadline = steady_clock::now() + APPLIED_TIMEOUT;
        while (true)
        {
            auto applied = read(feature.selector, feature.size, request::GET_CUR);
            // D455: emitter frequency and auto exposure mode keep their value while the depth function streams,
            // although SET_CUR succeeds.
            if (applied and *applied != value)
            {
                return make_unexpected(Errc::locked);
            }
            if (applied or applied.error() != Errc::busy)
            {
                return applied.transform([](int64_t) {});
            }
            if (steady_clock::now() > deadline)
            {
                return make_unexpected(Errc::timeout);
            }
            std::this_thread::sleep_for(POLL_PERIOD);
        }
    }

    result<bool> XuControls::locked(std::size_t index)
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
        return get(other).transform([&](int64_t value) { return value == locking; });
    }

    uvc::Model model_of(uvc::Model node, std::vector<Control> const& depth_unit, Role role)
    {
        node.controls.insert(node.controls.end(), depth_unit.begin(), depth_unit.end());
        node.gain_locked_by_auto_exposure = role == Role::color;
        return node;
    }
}
