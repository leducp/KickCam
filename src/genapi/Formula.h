#ifndef KICKCAM_GENAPI_FORMULA_H
#define KICKCAM_GENAPI_FORMULA_H

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "kickcam/Error.h"

namespace kickcam::genapi
{
    // Reads variables only in branches the formula takes.
    class Formula
    {
    public:
        // resolve returns a variable's index or no value for an unknown name. Parse errors include the position.
        static result<Formula, std::string> parse(std::string_view text,
                                                         std::function<std::optional<std::size_t>(std::string_view)> const& resolve);

        // IntSwissKnife and IntConverter use wrapping int64_t arithmetic. SwissKnife and Converter use double.
        template<typename T>
        result<T> evaluate(std::function<result<T>(std::size_t)> const& variable) const;

        // The recursion depth of an evaluation: parse fails above MAX_DEPTH.
        std::size_t height() const;

        // Limits both parser nesting and evaluation depth.
        static constexpr std::size_t MAX_DEPTH = 128;

    private:
        class Builder;

        enum class Op : uint8_t
        {
            Number, Variable,

            Negate, BitNot, Sgn, Neg, Abs, Sqrt, Trunc, Floor, Ceil, Round, Exp, Ln, Lg, Sin, Cos, Tan, Asin, Acos, Atan,

            Add, Subtract, Multiply, Divide, Remainder, Power, ShiftLeft, ShiftRight, BitAnd, BitOr, BitXor,
            Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual, RoundTo,

            // Operands evaluated only when needed
            And, Or, Choose,
        };

        struct Term
        {
            Op op;
            uint32_t a{0};             // operands: index of an earlier term
            uint32_t b{0};
            uint32_t c{0};
            std::size_t variable{0};
            int64_t integer{0};        // Number, in each mode
            double real{0.0};
        };

        template<typename T>
        result<T> eval(uint32_t index, std::function<result<T>(std::size_t)> const& variable) const;

        template<typename T>
        static T unary(Op op, T x);

        template<typename T>
        static result<T> binary(Op op, T a, T b);

        std::vector<Term> terms_; // the last term is the root
        std::size_t height_{0};
    };
}

#endif
