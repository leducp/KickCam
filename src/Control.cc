#include "kickcam/Control.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace kickcam
{
    namespace
    {
        constexpr std::array<char const*, 3> RATIOS{"Red", "Green", "Blue"};
        constexpr std::array<char const*, 3> GAINS{"RGain", "GGain", "BGain"};

        template<typename T>
        result<Reading> read(T const& node)
        {
            auto access = node.access();
            if (not access)
            {
                return std::unexpected(access.error());
            }
            auto value = node.get();
            if (not value)
            {
                return std::unexpected(value.error());
            }
            auto min = node.min();
            if (not min)
            {
                return std::unexpected(min.error());
            }
            auto max = node.max();
            if (not max)
            {
                return std::unexpected(max.error());
            }
            if (not (*min <= *max))
            {
                return make_unexpected(Errc::out_of_range);
            }
            return Reading{static_cast<double>(*value), static_cast<double>(*min), static_cast<double>(*max),
                           genapi::writable(*access)};
        }

        result<void> set(genapi::Float& node, double value)
        {
            return node.set(value);
        }

        result<void> set(genapi::Integer& node, double value)
        {
            return node.set(std::llround(value));
        }

        // The highest legal value is below max when max - min is not a multiple of the increment.
        double snap(double value, Reading const& reading, double increment)
        {
            double snapped = reading.min + std::round((value - reading.min) / increment) * increment;
            if (snapped > reading.max)
            {
                snapped -= increment;
            }
            return snapped;
        }

        // Zero when the feature takes any value.
        result<double> increment(genapi::Float const& node)
        {
            return node.inc().transform([](std::optional<double> increment)
            {
                if (increment and *increment > 0.0)
                {
                    return *increment;
                }
                return 0.0;
            });
        }

        result<double> increment(genapi::Integer const& node)
        {
            return node.inc().transform([](int64_t increment)
            {
                return static_cast<double>(std::max<int64_t>(increment, 1));
            });
        }

        template<typename T>
        result<bool> write(T& node, double wanted, Reading const& reading)
        {
            auto step = increment(node);
            if (not step)
            {
                return std::unexpected(step.error());
            }
            double next = wanted;
            if (*step > 0.0)
            {
                next = snap(wanted, reading, *step);
                // A value at or below zero does not scale: a rise from it that rounds back takes one increment.
                if (next == reading.value and reading.value <= 0.0 and wanted > reading.value)
                {
                    next += *step;
                }
            }
            if (next == reading.value or next > reading.max)
            {
                return false;
            }
            return set(node, next).transform([] { return true; });
        }

        // True when the value read back after the write differs from the one before.
        template<typename T>
        result<bool> change(T& node, double wanted, Reading const& reading)
        {
            return write(node, wanted, reading).and_then([&](bool written) -> result<bool>
            {
                if (not written)
                {
                    return false;
                }
                return node.get().transform([&](auto value) { return static_cast<double>(value) != reading.value; });
            });
        }

        // Narrows the bounds to a control that did not move: it counts as at its limit in that direction.
        void pin(double wanted, double current, double& low, double& high)
        {
            if (wanted > current)
            {
                high = current;
            }
            else
            {
                low = current;
            }
        }

        // A writable feature's max becomes the greatest legal value at or below ceiling. A read-only one keeps its value.
        template<typename T>
        result<Reading> read_below(T const& node, double ceiling)
        {
            auto reading = read(node);
            if (not reading)
            {
                return reading;
            }
            if (not reading->writable)
            {
                reading->min = reading->value;
                reading->max = reading->value;
                return reading;
            }
            auto step = increment(node);
            if (not step)
            {
                return std::unexpected(step.error());
            }
            reading->max = std::clamp(ceiling, reading->min, reading->max);
            if (*step > 0.0)
            {
                // The epsilon keeps round-off from dropping a ceiling on the grid by one increment.
                double const steps = std::floor((reading->max - reading->min) / *step + 1e-9);
                reading->max = std::min(reading->min + steps * *step, reading->max);
            }
            return reading;
        }

        template<typename F>
        auto visit(genapi::NodeMap& features, std::string_view name, F&& function)
        {
            if (auto* real = features.get<genapi::Float>(name))
            {
                return function(*real);
            }
            if (auto* integer = features.get<genapi::Integer>(name))
            {
                return function(*integer);
            }
            return decltype(function(std::declval<genapi::Float&>())){make_unexpected(Errc::not_available)};
        }

        result<char const*> select(genapi::NodeMap& features, Colour colour)
        {
            auto* selector = features.get<genapi::Enumeration>("BalanceRatioSelector");
            if (selector == nullptr)
            {
                return GAINS[channel(colour)];
            }
            return selector->set(RATIOS[channel(colour)]).transform([] { return "BalanceRatio"; });
        }
    }

    result<bool> step_feature(genapi::NodeMap& features, std::string_view name, double correction,
                              processing::Step const& policy)
    {
        if (processing::settled(correction, policy))
        {
            return false;
        }
        return visit(features, name, [&](auto& node)
        {
            return read(node).and_then([&](Reading const& reading)
            {
                return write(node, processing::step(reading.value, correction, reading.min, reading.max, policy), reading);
            });
        });
    }

    result<bool> step_exposure(genapi::NodeMap& features, processing::AutoExposure& automatic, double level,
                               processing::Exposure const& ceiling)
    {
        if (processing::settled(automatic.target / level, automatic.step))
        {
            return false;
        }
        auto time = visit(features, "ExposureTime", [&](auto& node) { return read_below(node, ceiling.time); });
        if (not time)
        {
            return std::unexpected(time.error());
        }
        bool decibels = false;
        auto gain = visit(features, "Gain", [&](auto& node)
        {
            decibels = node.unit() == "dB";
            return read_below(node, ceiling.gain);
        });
        if (not gain and gain.error() != Errc::not_available)
        {
            return std::unexpected(gain.error());
        }
        Reading gain_reading{};
        if (gain)
        {
            gain_reading = *gain;
        }
        Reading linear = gain_reading;
        if (decibels)
        {
            linear.value = std::pow(10.0, gain_reading.value / 20.0);
            linear.min = std::pow(10.0, gain_reading.min / 20.0);
            linear.max = std::pow(10.0, gain_reading.max / 20.0);
        }
        processing::AutoExposure damped = automatic;
        damped.step = automatic.damping.apply(automatic.step, automatic.target / level);
        processing::Exposure const current{time->value, linear.value};
        processing::Exposure low{time->min, linear.min};
        processing::Exposure high{time->max, linear.max};
        bool moved = false;
        // A camera can ignore a write within the bounds it declares, as the GE134GC does for Gain below 2.5. The control
        // then counts as at its limit and the other one moves in a second attempt.
        for (int attempt = 0; attempt < 2 and not moved; ++attempt)
        {
            processing::Exposure const next = damped.next(level, current, low, high);
            bool stuck = false;
            if (next.time != current.time)
            {
                auto done = visit(features, "ExposureTime", [&](auto& node) { return change(node, next.time, *time); });
                if (not done)
                {
                    return done;
                }
                moved = *done;
                if (not *done)
                {
                    pin(next.time, current.time, low.time, high.time);
                    stuck = true;
                }
            }
            if (next.gain != current.gain)
            {
                double wanted = next.gain;
                if (decibels)
                {
                    wanted = std::clamp(20.0 * std::log10(next.gain), gain_reading.min, gain_reading.max);
                }
                auto done = visit(features, "Gain", [&](auto& node) { return change(node, wanted, gain_reading); });
                if (not done)
                {
                    return done;
                }
                moved = moved or *done;
                if (not *done)
                {
                    pin(next.gain, current.gain, low.gain, high.gain);
                    stuck = true;
                }
            }
            if (not stuck)
            {
                break;
            }
        }
        if (moved)
        {
            automatic.settling.start();
        }
        return moved;
    }

    result<Reading> read_balance(genapi::NodeMap& features, Colour colour)
    {
        return select(features, colour).and_then([&](char const* name)
        {
            return visit(features, name, [](auto& node) { return read(node); });
        });
    }

    result<void> write_balance(genapi::NodeMap& features, Colour colour, double value)
    {
        return select(features, colour).and_then([&](char const* name)
        {
            return visit(features, name, [value](auto& node) { return set(node, value); });
        });
    }

    result<bool> step_white_balance(genapi::NodeMap& features, processing::AutoWhiteBalance& automatic,
                                    std::array<float, 3> const& factors)
    {
        bool stepped = false;
        result<bool> done{false};
        for (Colour colour : COLOURS)
        {
            double const factor = factors[channel(colour)];
            processing::Step const policy = automatic.damping[channel(colour)].apply(automatic.step, factor);
            if (processing::settled(factor, automatic.step))
            {
                continue;
            }
            done = select(features, colour).and_then([&](char const* name)
            {
                return step_feature(features, name, factor, policy);
            });
            if (not done)
            {
                break;
            }
            stepped = stepped or *done;
        }
        if (stepped)
        {
            automatic.settling.start();
        }
        if (not done)
        {
            return done;
        }
        return stepped;
    }

    result<std::size_t> payload_size(genapi::NodeMap& features)
    {
        auto* node = features.get<genapi::Integer>("PayloadSize");
        if (node == nullptr)
        {
            return make_unexpected(Errc::not_available);
        }
        auto size = node->get();
        if (not size)
        {
            return std::unexpected(size.error());
        }
        if (*size <= 0)
        {
            return make_unexpected(Errc::out_of_range);
        }
        return static_cast<std::size_t>(*size);
    }

    result<void> execute(genapi::NodeMap& features, std::string_view name)
    {
        auto* command = features.get<genapi::Command>(name);
        if (command == nullptr)
        {
            return make_unexpected(Errc::not_available);
        }
        return command->execute();
    }

    result<void> lock_parameters(genapi::NodeMap& features, bool locked)
    {
        auto* lock = features.get<genapi::Integer>("TLParamsLocked");
        if (lock == nullptr)
        {
            return {};
        }
        auto access = lock->access();
        if (not access)
        {
            return std::unexpected(access.error());
        }
        if (not genapi::writable(*access))
        {
            return {};
        }
        return lock->set(int64_t{locked});
    }
}
