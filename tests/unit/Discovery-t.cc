#include <net/if.h>

#include <gtest/gtest.h>

#include <string>
#include <string_view>

#include "kickcam/Discovery.h"
#include "kickcam/gev/Discovery.h"
#include "Listing.h"

using namespace kickcam;

TEST(Discovery, NamesAGigEDeviceByAddressMacSerialAndUserName)
{
    char interface[IF_NAMESIZE]{};
    ASSERT_NE(::if_indextoname(1, interface), nullptr);
    gev::Discovered device;
    device.info = {"KickCam", "FakeDevice", "0123", "1.0", "bench"};
    device.mac = {{0x02, 0x00, 0x01, 0x02, 0x03, 0x04}};
    device.control = {{{127, 0, 0, 1}}, gev::GVCP_PORT, 1};
    Discovered const camera = discovered(device);
    EXPECT_EQ(camera.spec, std::string{"gev:127.0.0.1%"} + interface);
    EXPECT_EQ(camera.location, "127.0.0.1");
    EXPECT_EQ(camera.detail, std::string{"MAC 02:00:01:02:03:04 on "} + interface);
    for (std::string_view id : {"127.0.0.1", "02:00:01:02:03:04", "0123", "bench"})
    {
        EXPECT_TRUE(answers(camera, id)) << id;
    }
    EXPECT_TRUE(answers(camera, std::string{"127.0.0.1%"} + interface));
    EXPECT_FALSE(answers(camera, "FakeDevice"));
}

TEST(Discovery, NamesAGigEDeviceOffTheGvcpPortWithItsPort)
{
    gev::Discovered device;
    device.control = {{{127, 0, 0, 1}}, 4000, 0};
    Discovered const camera = discovered(device);
    EXPECT_EQ(camera.spec, "gev:127.0.0.1:4000");
    EXPECT_TRUE(answers(camera, "127.0.0.1:4000"));
}

TEST(Discovery, NamesALocalCameraByNodeLocationSourceSerialAndAlias)
{
    Discovered const source{"uvc:/dev/video4", {"OBSBOT", "Meet SE", "SN1", "", ""}, "usb-0000:c6:00.3-1", "Meet SE", {}, {}};
    for (std::string_view id : {"/dev/video4", "usb-0000:c6:00.3-1", "usb-0000:c6:00.3-1/Meet SE", "SN1"})
    {
        EXPECT_TRUE(answers(source, id)) << id;
    }
    EXPECT_FALSE(answers(source, "uvc:/dev/video4"));

    Discovered const unnamed{"u3v:/dev/bus/usb/002/005", {}, "2-1", {}, "GUID 2676FA4E0001, 5000 Mb/s", {"2676FA4E0001"}};
    for (std::string_view id : {"/dev/bus/usb/002/005", "2-1", "2676FA4E0001"})
    {
        EXPECT_TRUE(answers(unnamed, id)) << id;
    }
    EXPECT_FALSE(answers(unnamed, ""));
    EXPECT_FALSE(answers(unnamed, "2-1/"));
}

TEST(Discovery, NamesTheVendorOnce)
{
    EXPECT_EQ(name_of({"OBSBOT", "Meet SE", "", "", ""}), "OBSBOT Meet SE");
    EXPECT_EQ(name_of({"Altair", "Altair", "", "", ""}), "Altair");
    EXPECT_EQ(name_of({"", "FakeU3v", "", "", ""}), "FakeU3v");
}

TEST(Discovery, FindsTheFakeCameraWithoutListingIt)
{
    auto found = find("fake:", 0ms);
    ASSERT_TRUE(found);
    EXPECT_EQ(found->spec, "fake:");
    EXPECT_EQ(name_of(found->info), "KickCam Fake camera");
    EXPECT_EQ(find("fake:/data/set", 0ms).value().location, "/data/set");
    EXPECT_EQ(fake_camera("/data/set").spec, "fake:/data/set");
}
