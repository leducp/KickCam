#include <limits>

#include "kickcam/Error.h"
#include "genapi/Value.h"

namespace kickcam::genapi
{
    template<typename T>
    result<T> Value<T>::get() const
    {
        return std::visit<result<T>>(Overloaded
        {
            [](T constant) { return constant; },
            [](Integer* integer) -> result<T> { return integer->get(); },
            [](Float* real) { return real->get().transform(narrow<T, double>); },
            [](Enumeration* enumeration) -> result<T> { return enumeration->get_int(); },
            [](Boolean* boolean) -> result<T> { return boolean->get(); },
        }, source);
    }

    template<typename T>
    result<void> Value<T>::set(T value)
    {
        return std::visit<result<void>>(Overloaded
        {
            [value](T& constant)
            {
                constant = value;
                return result<void>{};
            },
            [value](Integer* integer) { return integer->set(narrow<int64_t>(value)); },
            [value](Float* real) { return real->set(static_cast<double>(value)); },
            [value](Enumeration* enumeration) { return enumeration->set_int(narrow<int64_t>(value)); },
            [value](Boolean* boolean) { return boolean->set(value != 0); },
        }, source);
    }

    template<typename T>
    result<Access> Value<T>::access() const
    {
        return std::visit<result<Access>>(Overloaded
        {
            [](T) { return Access::RW; },
            [](Node const* node) { return node->access(); },
        }, source);
    }

    template<typename T>
    result<T> Value<T>::min() const
    {
        return std::visit<result<T>>(Overloaded
        {
            [](Integer* integer) -> result<T> { return integer->min(); },
            [](Float* real) { return real->min().transform(narrow<T, double>); },
            [](auto) { return std::numeric_limits<T>::lowest(); },
        }, source);
    }

    template<typename T>
    result<T> Value<T>::max() const
    {
        return std::visit<result<T>>(Overloaded
        {
            [](Integer* integer) -> result<T> { return integer->max(); },
            [](Float* real) { return real->max().transform(narrow<T, double>); },
            [](auto) { return std::numeric_limits<T>::max(); },
        }, source);
    }

    template<typename T>
    result<Increment<T>> Value<T>::inc() const
    {
        return std::visit<result<Increment<T>>>(Overloaded
        {
            [](Integer* integer) -> result<Increment<T>> { return integer->inc(); },
            [](Float* real) -> result<Increment<T>>
            {
                if constexpr (std::is_integral_v<T>)
                {
                    return no_increment<T>();
                }
                else
                {
                    return real->inc();
                }
            },
            [](auto) -> result<Increment<T>> { return no_increment<T>(); },
        }, source);
    }

    template struct Value<int64_t>;
    template struct Value<double>;
}
