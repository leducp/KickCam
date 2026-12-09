#ifndef KICKCAM_GENAPI_SWISS_KNIFE_NODES_H
#define KICKCAM_GENAPI_SWISS_KNIFE_NODES_H

#include <utility>

#include "kickcam/Error.h"
#include "genapi/NodeBase.h"
#include "genapi/Variables.h"

namespace kickcam::genapi
{
    template<typename T>
    class SwissKnifeNode final : public NumericBase<T>
    {
    public:
        using NumericBase<T>::NumericBase;

        result<T> min() const override;
        result<T> max() const override;
        result<Increment<T>> inc() const override;

        Variables<T> variables;
        Formula formula;

    private:
        result<Access> own_access() const override;
        result<T> read() const override;
        result<void> write(T value) override;
    };

    // Converters read pValue through FormulaFrom and write it through FormulaTo.
    template<typename T>
    class ConverterNode final : public NumericBase<T>
    {
    public:
        using NumericBase<T>::NumericBase;

        // FormulaFrom of the pValue bounds, ordered; the full range for a Varying slope.
        result<T> min() const override;
        result<T> max() const override;
        result<Increment<T>> inc() const override;

        Variables<T> variables{.converter = true};
        Formula to;
        Formula from;
        Value<T> value;
        bool varying{false};

    private:
        result<std::pair<T, T>> bounds() const;
        result<Access> own_access() const override;
        result<T> read() const override;
        result<void> write(T value) override;

        mutable Memo<result<std::pair<T, T>>> bounds_;
    };

    extern template class SwissKnifeNode<double>;
    extern template class SwissKnifeNode<int64_t>;
    extern template class ConverterNode<double>;
    extern template class ConverterNode<int64_t>;
}

#endif
