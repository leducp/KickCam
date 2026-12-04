#include <limits>

#include "kickcam/Error.h"
#include "genapi/Number.h"
#include "genapi/Value.h"

namespace kickcam::genapi
{
    result<int64_t> IntValue::get() const
    {
        return std::visit<result<int64_t>>(Overloaded
        {
            [](int64_t constant) { return constant; },
            [](Integer* integer) { return integer->get(); },
            [](Enumeration* enumeration) { return enumeration->get_int(); },
            [](Boolean* boolean) { return boolean->get(); },
            [](Float* real) { return real->get().transform(saturate); },
        }, source);
    }

    result<void> IntValue::set(int64_t value)
    {
        return std::visit<result<void>>(Overloaded
        {
            [value](int64_t& constant)
            {
                constant = value;
                return result<void>{};
            },
            [value](Integer* integer) { return integer->set(value); },
            [value](Enumeration* enumeration) { return enumeration->set_int(value); },
            [value](Boolean* boolean) { return boolean->set(value != 0); },
            [value](Float* real) { return real->set(static_cast<double>(value)); },
        }, source);
    }

    result<Access> IntValue::access() const
    {
        return std::visit<result<Access>>(Overloaded
        {
            [](int64_t) { return Access::RW; },
            [](Node const* node) { return node->access(); },
        }, source);
    }

    result<double> FloatValue::get() const
    {
        return std::visit<result<double>>(Overloaded
        {
            [](double constant) { return constant; },
            [](Float* real) { return real->get(); },
            [](Integer* integer) { return integer->get(); },
            [](Enumeration* enumeration) { return enumeration->get_int(); },
        }, source);
    }

    result<void> FloatValue::set(double value)
    {
        return std::visit<result<void>>(Overloaded
        {
            [value](double& constant)
            {
                constant = value;
                return result<void>{};
            },
            [value](Float* real) { return real->set(value); },
            [value](Integer* integer) { return integer->set(saturate(value)); },
            [value](Enumeration* enumeration) { return enumeration->set_int(saturate(value)); },
        }, source);
    }

    result<Access> FloatValue::access() const
    {
        return std::visit<result<Access>>(Overloaded
        {
            [](double) { return Access::RW; },
            [](Node const* node) { return node->access(); },
        }, source);
    }

    result<int64_t> IntValue::min() const
    {
        return std::visit<result<int64_t>>(Overloaded
        {
            [](Integer* integer) { return integer->min(); },
            [](Float* real) { return real->min().transform(saturate); },
            [](auto) { return std::numeric_limits<int64_t>::min(); },
        }, source);
    }

    result<int64_t> IntValue::max() const
    {
        return std::visit<result<int64_t>>(Overloaded
        {
            [](Integer* integer) { return integer->max(); },
            [](Float* real) { return real->max().transform(saturate); },
            [](auto) { return std::numeric_limits<int64_t>::max(); },
        }, source);
    }

    result<int64_t> IntValue::inc() const
    {
        return std::visit<result<int64_t>>(Overloaded
        {
            [](Integer* integer) { return integer->inc(); },
            [](auto) { return int64_t{1}; },
        }, source);
    }

    result<double> FloatValue::min() const
    {
        return std::visit<result<double>>(Overloaded
        {
            [](Float* real) { return real->min(); },
            [](Integer* integer) { return integer->min(); },
            [](auto) { return std::numeric_limits<double>::lowest(); },
        }, source);
    }

    result<double> FloatValue::max() const
    {
        return std::visit<result<double>>(Overloaded
        {
            [](Float* real) { return real->max(); },
            [](Integer* integer) { return integer->max(); },
            [](auto) { return std::numeric_limits<double>::max(); },
        }, source);
    }

    result<std::optional<double>> FloatValue::inc() const
    {
        return std::visit<result<std::optional<double>>>(Overloaded
        {
            [](Float* real) { return real->inc(); },
            [](Integer* integer) { return integer->inc(); },
            [](auto) { return std::nullopt; },
        }, source);
    }
}
