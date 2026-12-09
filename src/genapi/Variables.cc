#include <algorithm>
#include <functional>
#include <utility>

#include "kickcam/Error.h"
#include "genapi/Variables.h"

namespace kickcam::genapi
{
    template<typename T>
    std::optional<std::size_t> Variables<T>::find(std::string_view name) const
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
    result<T> Variables<T>::evaluate(Formula const& formula, T argument) const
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
                [&](Value<T> const& node) -> result<T>
                {
                    switch (variable.property)
                    {
                        case Property::Value: { return node.get(); }
                        case Property::Min:   { return node.min(); }
                        case Property::Max:   { return node.max(); }
                        case Property::Inc:   { break; }
                    }
                    if (auto const* integer = std::get_if<Integer*>(&node.source))
                    {
                        return (*integer)->inc();
                    }
                    // A float without an increment has an Inc of 0.
                    return std::get<Float*>(node.source)->inc().transform([](std::optional<double> step) { return narrow<T>(step.value_or(0.0)); });
                },
                [](EnumEntry const* entry) -> result<T> { return entry->value(); },
                [&](Expression expression)
                {
                    std::optional<result<T>>& slot = computed[expression.index];
                    if (not slot)
                    {
                        slot = expressions[expression.index].template evaluate<T>(value);
                    }
                    return *slot;
                },
            }, variable.source);
        };
        return formula.evaluate<T>(value);
    }

    template struct Variables<int64_t>;
    template struct Variables<double>;
}
