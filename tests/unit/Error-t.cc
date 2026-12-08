#include <gtest/gtest.h>

#include "kickcam/Error.h"

using namespace kickcam;

TEST(Error, ConvertsToErrorCode)
{
    std::error_code const code = Errc::locked;
    EXPECT_EQ(code.category().name(), std::string{"kickcam"});
    EXPECT_EQ(code.message(), "feature locked");
}

TEST(Error, BuildsFromErrcAndErrorCode)
{
    Error const from_errc = Errc::busy;
    Error const from_code = std::make_error_code(std::errc::io_error);
    EXPECT_EQ(from_errc.code, make_error_code(Errc::busy));
    EXPECT_EQ(from_code.code, std::make_error_code(std::errc::io_error));
    EXPECT_TRUE(from_errc.detail.empty());
}

TEST(Error, ComparesWithCodesAndConditions)
{
    Error const error{Errc::out_of_range, "Width 8 above maximum 4"};
    EXPECT_TRUE(error == Errc::out_of_range);
    EXPECT_TRUE(error != Errc::busy);
    EXPECT_TRUE(Errc::out_of_range == error);
    EXPECT_TRUE(error == make_error_code(Errc::out_of_range));
    EXPECT_TRUE(Error{std::make_error_code(std::errc::no_such_device)} == std::errc::no_such_device);
    EXPECT_TRUE(error != std::errc::no_such_device);
}

TEST(Error, MessageAddsTheDetail)
{
    EXPECT_EQ(Error{Errc::timeout}.message(), "no answer from the device");
    EXPECT_EQ((Error{Errc::out_of_range, "Width 8 above maximum 4"}.message()), "value out of range (Width 8 above maximum 4)");
}

TEST(Error, ResultCarriesError)
{
    result<int> failed = make_unexpected(Errc::locked, "Width");
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error(), Errc::locked);
    EXPECT_EQ(failed.error().detail, "Width");
}
