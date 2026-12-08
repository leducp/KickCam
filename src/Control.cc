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

        bool settled(double correction, processing::Step const& policy)
        {
            return std::abs(correction - 1.0) < policy.tolerance;
        }

        template<typename T>
        result<Setting> read(T const& node)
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
            return Setting{static_cast<double>(*value), static_cast<double>(*min), static_cast<double>(*max),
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
        double snap(double value, Setting const& setting, double increment)
        {
            double snapped = setting.min + std::round((value - setting.min) / increment) * increment;
            if (snapped > setting.max)
            {
                snapped -= increment;
            }
            return snapped;
        }

        result<double> legal(genapi::Float const& node, double value, Setting const& setting)
        {
            auto increment = node.inc();
            if (not increment)
            {
                return std::unexpected(increment.error());
            }
            if (not *increment or not (**increment > 0.0))
            {
                return value;
            }
            return snap(value, setting, **increment);
        }

        result<double> legal(genapi::Integer const& node, double value, Setting const& setting)
        {
            auto increment = node.inc();
            if (not increment)
            {
                return std::unexpected(increment.error());
            }
            return snap(value, setting, static_cast<double>(std::max<int64_t>(*increment, 1)));
        }

        template<typename T>
        result<bool> step(T& node, double correction, processing::Step const& policy)
        {
            auto setting = read(node);
            if (not setting)
            {
                return std::unexpected(setting.error());
            }
            if (not (setting->min <= setting->max))
            {
                return make_unexpected(Errc::out_of_range);
            }
            double const wanted = processing::step(setting->value, correction, setting->min, setting->max, policy);
            auto snapped = legal(node, wanted, *setting);
            if (not snapped)
            {
                return std::unexpected(snapped.error());
            }
            if (*snapped == setting->value)
            {
                return false;
            }
            return set(node, *snapped).transform([] { return true; });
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
        if (settled(correction, policy))
        {
            return false;
        }
        return visit(features, name, [&](auto& node) { return step(node, correction, policy); });
    }

    result<Setting> read_balance(genapi::NodeMap& features, Colour colour)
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

    result<bool> step_white_balance(genapi::NodeMap& features, std::array<float, 3> const& correction,
                                    processing::Step const& policy)
    {
        bool stepped = false;
        for (Colour colour : COLOURS)
        {
            double const factor = correction[channel(colour)];
            if (settled(factor, policy))
            {
                continue;
            }
            auto done = select(features, colour).and_then([&](char const* name)
            {
                return step_feature(features, name, factor, policy);
            });
            if (not done)
            {
                return done;
            }
            stepped = stepped or *done;
        }
        return stepped;
    }
}
