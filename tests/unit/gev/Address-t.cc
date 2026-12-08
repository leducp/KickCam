#include <net/if.h>

#include <gtest/gtest.h>

#include <string>

#include "kickcam/Error.h"
#include "kickcam/gev/Address.h"

using namespace kickcam;
using namespace kickcam::gev;

TEST(Address, PrintsDottedAndColonForms)
{
    EXPECT_EQ(to_string(Ipv4{{169, 254, 1, 10}}), "169.254.1.10");
    EXPECT_EQ(to_string(MacAddress{{0xdc, 0xa5, 0x01, 0xf8, 0xe5, 0x83}}), "dc:a5:01:f8:e5:83");
}

TEST(Address, ReadsAnEndpointWithItsInterface)
{
    EXPECT_EQ(to_endpoint("169.254.1.10"), (Endpoint{{{169, 254, 1, 10}}, GVCP_PORT, 0}));
    char name[IF_NAMESIZE]{};
    ASSERT_NE(::if_indextoname(1, name), nullptr);
    EXPECT_EQ(to_endpoint(std::string{"127.0.0.1%"} + name), (Endpoint{{{127, 0, 0, 1}}, GVCP_PORT, 1}));
    EXPECT_EQ(to_endpoint("127.0.0.1%kickcam-none").error(), Errc::device_lost);
    EXPECT_EQ(to_endpoint("camera.local").error(), Errc::invalid_parameter);
    EXPECT_EQ(to_endpoint("dc:a5:01:f8:e5:83").error(), Errc::invalid_parameter);
}
