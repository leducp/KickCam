#include <gtest/gtest.h>

#include "Labels.h"

using namespace kickcam::viewer;

TEST(Labels, spaces_entry_names)
{
    EXPECT_EQ(spaced("BayerRG12Packed"), "Bayer RG 12 Packed");
    EXPECT_EQ(spaced("BayerGB8"), "Bayer GB 8");
    EXPECT_EQ(spaced("RGB8"), "RGB 8");
    EXPECT_EQ(spaced("Mono8"), "Mono 8");
    EXPECT_EQ(spaced("Continuous"), "Continuous");
}
