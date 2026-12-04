#include <gtest/gtest.h>

#include "kickcam/Error.h"
#include "kickcam/gev/Discovery.h"
#include "FakeDevice.h"

using namespace kickcam;
using namespace kickcam::gev;
using namespace std::chrono_literals;

TEST(Discovery, AsksOneAddress)
{
    FakeDevice fake;
    auto device = discover(fake.endpoint(), 1s);
    ASSERT_TRUE(device) << device.error().message();
    EXPECT_EQ(device->info.vendor, "KickCam");
    EXPECT_EQ(device->info.model, "FakeDevice");
    EXPECT_EQ(device->info.version, "1.0");
    EXPECT_EQ(device->info.serial, "0123456789abcdef");
    EXPECT_EQ(device->info.user_name, "bench");
    EXPECT_EQ(device->mac, FakeDevice::MAC);
    EXPECT_EQ(device->control.address, fake.endpoint().address);
    EXPECT_EQ(device->control.port, fake.endpoint().port);
    EXPECT_NE(device->control.interface_index, 0u);
    EXPECT_EQ(device->netmask, (Ipv4{{255, 0, 0, 0}}));
    EXPECT_EQ(device->gateway, (Ipv4{{127, 0, 0, 254}}));
    EXPECT_EQ(fake.discovery_flags(), gvcp::ACK_REQUIRED);
}

TEST(Discovery, TimesOutWithoutAnswer)
{
    FakeDevice fake;
    fake.inject({Fault::drop_command});
    auto device = discover(fake.endpoint(), 100ms);
    ASSERT_FALSE(device);
    EXPECT_EQ(device.error(), Errc::timeout);
}

TEST(Discovery, BroadcastsOnEveryInterface)
{
    // Which devices answer depends on the host; the broadcast itself must work.
    auto devices = discover(100ms);
    ASSERT_TRUE(devices) << devices.error().message();
}
