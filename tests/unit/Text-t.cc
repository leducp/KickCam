#include <gtest/gtest.h>

#include "Text.h"

using namespace kickcam;

TEST(Text, ComparesLettersWithoutCase)
{
    EXPECT_TRUE(same_letters("Local", "local"));
    EXPECT_TRUE(same_letters("FILE", "file"));
    EXPECT_TRUE(same_letters("W.Max_2", "w.MAX_2"));
    EXPECT_FALSE(same_letters("local", "locals"));
    EXPECT_FALSE(same_letters("a", "b"));
    EXPECT_FALSE(same_letters("@", "`")); // 0x40 and 0x60 differ by the case bit, but are no letters
}
