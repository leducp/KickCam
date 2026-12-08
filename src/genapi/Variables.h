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

namespace kickcam::genapi
{
    struct Variables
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

        struct Variable
        {
            std::string name;
            std::variant<int64_t, double, Integer*, Float*, Enumeration*, Boolean*, EnumEntry const*, Expression> source{int64_t{0}};
            Property property{Property::Value};
        };

        // TO and FROM both resolve to ARGUMENT.
        std::optional<std::size_t> find(std::string_view name) const;

        // ARGUMENT evaluates to argument, the value a converter converts.
        template<typename T>
        result<T> evaluate(Formula const& formula, T argument) const;

        static constexpr std::size_t ARGUMENT = std::numeric_limits<std::size_t>::max();

        std::vector<Variable> variables;
        std::vector<Formula> expressions;
        bool converter{false};
    };
}

#endif
