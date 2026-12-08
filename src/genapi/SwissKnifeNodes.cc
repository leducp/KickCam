#include <algorithm>
#include <limits>

#include "kickcam/Error.h"
#include "genapi/SwissKnifeNodes.h"

namespace kickcam::genapi
{
    template<typename T>
    result<T> SwissKnifeNode<T>::min() const
    {
        return std::numeric_limits<T>::lowest();
    }

    template<typename T>
    result<T> SwissKnifeNode<T>::max() const
    {
        return std::numeric_limits<T>::max();
    }

    template<typename T>
    result<Increment<T>> SwissKnifeNode<T>::inc() const
    {
        return no_increment<T>();
    }

    template<typename T>
    result<Access> SwissKnifeNode<T>::own_access() const
    {
        return Access::RO;
    }

    template<typename T>
    result<T> SwissKnifeNode<T>::read() const
    {
        return variables.evaluate(formula, T{0});
    }

    template<typename T>
    result<void> SwissKnifeNode<T>::write(T)
    {
        return make_unexpected(Errc::not_writable);
    }

    template<typename T>
    result<T> ConverterNode<T>::min() const
    {
        if (varying)
        {
            return std::numeric_limits<T>::lowest();
        }
        return bounds_.get(this->evaluation_, [this] { return bounds(); }).transform([](std::pair<T, T> range) { return range.first; });
    }

    template<typename T>
    result<T> ConverterNode<T>::max() const
    {
        if (varying)
        {
            return std::numeric_limits<T>::max();
        }
        return bounds_.get(this->evaluation_, [this] { return bounds(); }).transform([](std::pair<T, T> range) { return range.second; });
    }

    template<typename T>
    result<Increment<T>> ConverterNode<T>::inc() const
    {
        return no_increment<T>();
    }

    template<typename T>
    result<std::pair<T, T>> ConverterNode<T>::bounds() const
    {
        auto low = value.min();
        if (not low)
        {
            return std::unexpected(low.error());
        }
        auto high = value.max();
        if (not high)
        {
            return std::unexpected(high.error());
        }
        auto a = variables.evaluate(from, *low);
        if (not a)
        {
            return std::unexpected(a.error());
        }
        auto b = variables.evaluate(from, *high);
        if (not b)
        {
            return std::unexpected(b.error());
        }
        return std::pair{std::min(*a, *b), std::max(*a, *b)};
    }

    template<typename T>
    result<Access> ConverterNode<T>::own_access() const
    {
        return value.access();
    }

    template<typename T>
    result<T> ConverterNode<T>::read() const
    {
        auto raw = value.get();
        if (not raw)
        {
            return std::unexpected(raw.error());
        }
        return variables.evaluate(from, *raw);
    }

    template<typename T>
    result<void> ConverterNode<T>::write(T converted)
    {
        auto raw = variables.evaluate(to, converted);
        if (not raw)
        {
            return std::unexpected(raw.error());
        }
        return value.set(*raw);
    }

    template class SwissKnifeNode<double>;
    template class SwissKnifeNode<int64_t>;
    template class ConverterNode<double>;
    template class ConverterNode<int64_t>;
}
