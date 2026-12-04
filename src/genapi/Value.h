#ifndef KICKCAM_GENAPI_VALUE_H
#define KICKCAM_GENAPI_VALUE_H

#include <optional>
#include <variant>

#include "kickcam/Error.h"
#include "kickcam/genapi/Node.h"

namespace kickcam::genapi
{
    // A visitor made of lambdas, for std::visit.
    template<typename... Lambdas>
    struct Overloaded : Lambdas...
    {
        using Lambdas::operator() ...;
    };

    // A constant, or the value of an Integer, Enumeration, Boolean or Float node.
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

    // A constant, or the value of a Float, Integer or Enumeration node.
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

    // The table entry whose key is the index's current value; fallback without an index or a matching key.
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
