#include <gtest/gtest.h>

#include "kickcam/gev/Address.h"

using namespace kickcam::gev;

TEST(Address, PrintsDottedAndColonForms)
{
    EXPECT_EQ(to_string(Ipv4{{169, 254, 1, 10}}), "169.254.1.10");
    EXPECT_EQ(to_string(MacAddress{{0xdc, 0xa5, 0x01, 0xf8, 0xe5, 0x83}}), "dc:a5:01:f8:e5:83");
}
