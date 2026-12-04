#include <gtest/gtest.h>

#include <limits>

#include "kickcam/Error.h"
#include "genapi/Number.h"

using namespace kickcam;
using namespace kickcam::genapi;

TEST(Number, ReadsHexOrDecimalIntegers)
{
    EXPECT_EQ(to_int("42"), 42);
    EXPECT_EQ(to_int("-7"), -7);
    EXPECT_EQ(to_int("0x1F"), 31);
    EXPECT_EQ(to_int("0xFFFFFFFFFFFFFFFF"), -1);
}

TEST(Number, RejectsMalformedIntegers)
{
    for (std::string_view text : {"", "x", "12a", "0x", "0xG", " 1", "1.5"})
    {
        EXPECT_EQ(to_int(text).error(), Errc::invalid_value) << text;
    }
}

TEST(Number, RejectsIntegersThatDoNotFit)
{
    EXPECT_EQ(to_int("9223372036854775808").error(), Errc::out_of_range);
    EXPECT_EQ(to_int("0x10000000000000000").error(), Errc::out_of_range);
}

TEST(Number, ReadsFloats)
{
    EXPECT_EQ(to_double("1.5"), 1.5);
    EXPECT_EQ(to_double("-2e3"), -2000.0);
    EXPECT_EQ(to_double("1.7976931348623157e308"), std::numeric_limits<double>::max());
}

TEST(Number, RejectsMalformedFloats)
{
    for (std::string_view text : {"", "abc", "1.5x", "1,5"})
    {
        EXPECT_EQ(to_double(text).error(), Errc::invalid_value) << text;
    }
}

TEST(Number, RejectsFloatsThatDoNotFit)
{
    EXPECT_EQ(to_double("1e999").error(), Errc::out_of_range);
    EXPECT_EQ(to_double("-1e999").error(), Errc::out_of_range);
}
