#include <algorithm>
#include <type_traits>
#include <utility>

#include "kickcam/Error.h"
#include "genapi/Number.h"
#include "genapi/Value.h"
#include "genapi/Variables.h"

namespace kickcam::genapi
{
    namespace
    {
        result<int64_t> read(Integer const& node, Variables::Property property)
        {
            switch (property)
            {
                case Variables::Property::Value: { return node.get(); }
                case Variables::Property::Min:   { return node.min(); }
                case Variables::Property::Max:   { return node.max(); }
                case Variables::Property::Inc:   { return node.inc(); }
            }
            std::unreachable();
        }

        // A float without an increment has an Inc of 0.
        result<double> read(Float const& node, Variables::Property property)
        {
            switch (property)
            {
                case Variables::Property::Value: { return node.get(); }
                case Variables::Property::Min:   { return node.min(); }
                case Variables::Property::Max:   { return node.max(); }
                case Variables::Property::Inc:   { return node.inc().transform([](std::optional<double> step) { return step.value_or(0.0); }); }
            }
            std::unreachable();
        }

        // An integer formula saturates the floats it reads.
        template<typename T>
        result<T> narrow(result<double> value)
        {
            if constexpr (std::is_integral_v<T>)
            {
                return value.transform(saturate);
            }
            else
            {
                return value;
            }
        }
    }

    std::optional<std::size_t> Variables::find(std::string_view name) const
    {
        if (converter and (name == "TO" or name == "FROM"))
        {
            return ARGUMENT;
        }
        auto it = std::ranges::find(variables, name, &Variable::name);
        if (it == variables.end())
        {
            return std::nullopt;
        }
        return static_cast<std::size_t>(it - variables.begin());
    }

    template<typename T>
    result<T> Variables::evaluate(Formula const& formula, T argument) const
    {
        // An expression may name an earlier one more than once.
        std::vector<std::optional<result<T>>> computed(expressions.size());
        std::function<result<T>(std::size_t)> value;
        value = [&](std::size_t index) -> result<T>
        {
            if (index == ARGUMENT)
            {
                return argument;
            }
            Variable const& variable = variables[index];
            return std::visit<result<T>>(Overloaded
            {
                [](int64_t constant) { return static_cast<T>(constant); },
                [](double constant) { return narrow<T>(constant); },
                [&](Integer* node) { return read(*node, variable.property); },
                [&](Float* node) { return narrow<T>(read(*node, variable.property)); },
                [](Enumeration* node) { return node->get_int(); },
                [](Boolean* node) { return node->get(); },
                [](EnumEntry const* entry) { return entry->value(); },
                [&](Expression expression)
                {
                    std::optional<result<T>>& slot = computed[expression.index];
                    if (not slot)
                    {
                        slot = expressions[expression.index].evaluate<T>(value);
                    }
                    return *slot;
                },
            }, variable.source);
        };
        return formula.evaluate<T>(value);
    }

    template result<int64_t> Variables::evaluate<int64_t>(Formula const&, int64_t) const;
    template result<double> Variables::evaluate<double>(Formula const&, double) const;
}
