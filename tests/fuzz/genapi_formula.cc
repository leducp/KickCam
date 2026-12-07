#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <tuple>

#include "genapi/Formula.h"

using namespace kickcam;
using namespace kickcam::genapi;

namespace
{
    constexpr int64_t MIN = std::numeric_limits<int64_t>::min();
    constexpr int64_t MAX = std::numeric_limits<int64_t>::max();

    // A to Y; Z fails to read.
    constexpr std::array<int64_t, 25> VALUES{0, 1, -1, 2, -2, 3, 7, 8, 31, 32, 63, 64, 65, 255, 1000, -1000, 0x7FFFFFFF,
                                             -0x80000000LL, 0xFFFFFFFFLL, MAX, MIN, MAX - 1, MIN + 1, 1LL << 62, -(1LL << 62)};
    constexpr std::size_t FAILING = VALUES.size();

    std::optional<std::size_t> resolve(std::string_view name)
    {
        if (name.size() == 1 and name[0] >= 'A' and name[0] <= 'Z')
        {
            return static_cast<std::size_t>(name[0] - 'A');
        }
        return std::nullopt;
    }

    template<typename T>
    result<T> variable(std::size_t index)
    {
        if (index == FAILING)
        {
            return make_unexpected(Errc::not_readable);
        }
        return static_cast<T>(VALUES[index]);
    }
}

extern "C" int LLVMFuzzerTestOneInput(uint8_t const* data, std::size_t size)
{
    if (size > 4096)
    {
        return -1;
    }
    auto formula = Formula::parse({reinterpret_cast<char const*>(data), size}, resolve);
    if (formula)
    {
        std::ignore = formula->evaluate<int64_t>(variable<int64_t>);
        std::ignore = formula->evaluate<double>(variable<double>);
    }
    return 0;
}
