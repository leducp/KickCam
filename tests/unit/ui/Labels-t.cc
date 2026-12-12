#include <gtest/gtest.h>

#include "Labels.h"

using namespace kickcam::ui;

TEST(Labels, spaces_entry_names)
{
    EXPECT_EQ(spaced("BayerRG12Packed"), "Bayer RG 12 Packed");
    EXPECT_EQ(spaced("BayerGB8"), "Bayer GB 8");
    EXPECT_EQ(spaced("RGB8"), "RGB 8");
    EXPECT_EQ(spaced("Mono8"), "Mono 8");
    EXPECT_EQ(spaced("Continuous"), "Continuous");
}

TEST(Labels, transport_of_names_the_spec_transport)
{
    EXPECT_EQ(transport_of("gev:192.168.88.5%eth0"), "GigE Vision");
    EXPECT_EQ(transport_of("u3v:/dev/bus/usb/002/005"), "USB3 Vision");
    EXPECT_EQ(transport_of("playerone:4-2"), "Player One");
    EXPECT_EQ(transport_of("virtual:x"), "virtual");
}
