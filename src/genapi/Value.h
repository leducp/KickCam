#ifndef KICKCAM_GENAPI_VALUE_H
#define KICKCAM_GENAPI_VALUE_H

#include <optional>
#include <type_traits>
#include <variant>

#include "kickcam/Error.h"
#include "kickcam/genapi/Node.h"

namespace kickcam::genapi
{
    template<typename... Lambdas>
    struct Overloaded : Lambdas...
    {
        using Lambdas::operator() ...;
    };

    struct IntValue
    {
        result<int64_t> get() const;
        result<void> set(int64_t value);
        result<Access> access() const;

        // The bounds of an Integer or Float node; the full int64 range and 1 otherwise.
        result<int64_t> min() const;
        result<int64_t> max() const;
        result<int64_t> inc() const;

        std::variant<int64_t, Integer*, Enumeration*, Boolean*, Float*> source{int64_t{0}};
    };

    struct FloatValue
    {
        result<double> get() const;
        result<void> set(double value);
        result<Access> access() const;

        // The bounds of a Float or Integer node; the full double range and no increment otherwise.
        result<double> min() const;
        result<double> max() const;
        result<std::optional<double>> inc() const;

        std::variant<double, Float*, Integer*, Enumeration*> source{0.0};
    };

    template<typename T>
    using ValueOf = std::conditional_t<std::is_integral_v<T>, IntValue, FloatValue>;

    // Uses fallback when the index is absent or has no matching entry.
    template<typename Value, typename Table>
    result<Value*> select(std::optional<IntValue> const& index, Table& table, Value& fallback)
    {
        if (not index)
        {
            return &fallback;
        }
        auto key = index->get();
        if (not key)
        {
            return std::unexpected(key.error());
        }
        for (auto& [entry_key, entry] : table)
        {
            if (entry_key == *key)
            {
                return &entry;
            }
        }
        return &fallback;
    }
}

#endif
