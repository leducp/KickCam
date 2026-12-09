#ifndef KICKCAM_GENAPI_VALUE_H
#define KICKCAM_GENAPI_VALUE_H

#include <optional>
#include <type_traits>
#include <variant>

#include "kickcam/Error.h"
#include "kickcam/genapi/Node.h"
#include "genapi/Number.h"

namespace kickcam::genapi
{
    template<typename... Lambdas>
    struct Overloaded : Lambdas...
    {
        using Lambdas::operator() ...;
    };

    // Integer for int64_t, Float for double.
    template<typename T>
    using InterfaceOf = std::conditional_t<std::is_integral_v<T>, Integer, Float>;

    template<typename T>
    using Increment = std::conditional_t<std::is_integral_v<T>, int64_t, std::optional<double>>;

    // 1 for an integer, none for a float.
    template<typename T>
    Increment<T> no_increment()
    {
        if constexpr (std::is_integral_v<T>)
        {
            return int64_t{1};
        }
        else
        {
            return std::nullopt;
        }
    }

    // An integer saturates a float.
    template<typename T, typename U>
    T narrow(U value)
    {
        if constexpr (std::is_integral_v<T> and std::is_floating_point_v<U>)
        {
            return saturate(value);
        }
        else
        {
            return static_cast<T>(value);
        }
    }

    template<typename T>
    struct Value
    {
        result<T> get() const;
        result<void> set(T value);
        result<Access> access() const;

        // The bounds of an Integer or Float node, the full range of T otherwise. An integer ignores a float's
        // increment.
        result<T> min() const;
        result<T> max() const;
        result<Increment<T>> inc() const;

        // A float value never holds a Boolean.
        std::variant<T, Integer*, Float*, Enumeration*, Boolean*> source{T{0}};
    };

    extern template struct Value<int64_t>;
    extern template struct Value<double>;

    using IntValue = Value<int64_t>;

    // Uses fallback when the index is absent or has no matching entry.
    template<typename V, typename Table>
    result<V*> select(std::optional<IntValue> const& index, Table& table, V& fallback)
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
