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

TEST(Address, ReadsAPortBeforeTheInterface)
{
    EXPECT_EQ(to_endpoint("169.254.1.10:4000"), (Endpoint{{{169, 254, 1, 10}}, 4000, 0}));
    EXPECT_EQ(to_endpoint("169.254.1.10:65535"), (Endpoint{{{169, 254, 1, 10}}, 65535, 0}));
    char name[IF_NAMESIZE]{};
    ASSERT_NE(::if_indextoname(1, name), nullptr);
    EXPECT_EQ(to_endpoint(std::string{"127.0.0.1:1%"} + name), (Endpoint{{{127, 0, 0, 1}}, 1, 1}));
    EXPECT_EQ(to_endpoint("127.0.0.1:4000%kickcam-none").error(), Errc::device_lost);
}

TEST(Address, RejectsABadPort)
{
    for (char const* text : {"127.0.0.1:", "127.0.0.1:0", "127.0.0.1:65536", "127.0.0.1:99999999999", "127.0.0.1:-1",
                             "127.0.0.1:+80", "127.0.0.1:80a", "127.0.0.1: 80", "127.0.0.1:80:81", "127.0.0.1:%lo"})
    {
        auto const endpoint = to_endpoint(text);
        ASSERT_FALSE(endpoint) << text;
        EXPECT_EQ(endpoint.error(), Errc::invalid_parameter) << text;
        EXPECT_TRUE(endpoint.error().detail.starts_with(text)) << endpoint.error().detail;
    }
}
