#include <gtest/gtest.h>

#include "kickcam/processing/VulkanDemosaic.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::processing;

TEST(VulkanUnavailable, ListsAndCreatesNothing)
{
    EXPECT_EQ(error_of(VulkanDemosaic::devices()), Errc::not_implemented);
    EXPECT_EQ(error_of(VulkanDemosaic::create(8, 6)), Errc::not_implemented);
}
