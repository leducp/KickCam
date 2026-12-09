#ifndef KICKCAM_GENAPI_VARIABLES_H
#define KICKCAM_GENAPI_VARIABLES_H

#include <limits>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/genapi/Node.h"
#include "genapi/Formula.h"
#include "genapi/Value.h"

namespace kickcam::genapi
{
    enum class Property
    {
        Value,
        Min,
        Max,
        Inc,
    };

    struct Expression
    {
        std::size_t index;
    };

    template<typename T>
    struct Variables
    {
        struct Variable
        {
            std::string name;
            std::variant<Value<T>, EnumEntry const*, Expression> source{Value<T>{}};
            Property property{Property::Value}; // Min, Max and Inc only on an Integer or a Float
        };

        // TO and FROM both resolve to ARGUMENT.
        std::optional<std::size_t> find(std::string_view name) const;

        // ARGUMENT evaluates to argument, the value a converter converts.
        result<T> evaluate(Formula const& formula, T argument) const;

        static constexpr std::size_t ARGUMENT = std::numeric_limits<std::size_t>::max();

        std::vector<Variable> variables;
        std::vector<Formula> expressions;
        bool converter{false};
    };

    extern template struct Variables<int64_t>;
    extern template struct Variables<double>;
}

#endif
