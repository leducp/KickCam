#include <gtest/gtest.h>

#include <array>
#include <system_error>
#include <thread>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Discovery.h"
#include "gev/Gvcp.h"
#include "gev/Socket.h"
#include "FakeDevice.h"
#include "StoppableThread.h"

using namespace kickcam;
using namespace kickcam::gev;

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

TEST(Discovery, ReportsTheStatusOfAnErrorAnswer)
{
    FakeDevice fake;
    fake.inject({Fault::status, {}, gvcp::status::BUSY});
    auto device = discover(fake.endpoint(), 1s);
    ASSERT_FALSE(device);
    EXPECT_EQ(device.error(), Errc::busy);
}

TEST(Discovery, RejectsAShortAnswer)
{
    auto responder = Socket::open(0);
    ASSERT_TRUE(responder);
    auto answer_short = [&]
    {
        std::array<uint8_t, gvcp::MAX_PACKET> buffer{};
        auto request = responder->receive(buffer, steady_clock::now() + 1s);
        ASSERT_TRUE(request);
        auto command = gvcp::decode_command(std::span{buffer}.first(request->size));
        ASSERT_TRUE(command);
        gvcp::Packet packet;
        std::vector<uint8_t> const truncated(16);
        Endpoint const to{request->from.address, request->from.port, 0};
        EXPECT_TRUE(responder->send(to, gvcp::encode_ack(packet, 0, gvcp::Command::discovery_ack, command->id, truncated)));
    };
    StoppableThread device{answer_short};

    auto found = discover({{{127, 0, 0, 1}}, responder->port(), 0}, 1s);
    ASSERT_FALSE(found);
    EXPECT_EQ(found.error(), Errc::protocol_error);
}

TEST(Discovery, BroadcastDiscoverySucceeds)
{
    // Which devices answer depends on the host; the broadcast itself must work.
    auto devices = discover(100ms);
    if (not devices and devices.error() == std::errc::host_unreachable)
    {
        GTEST_SKIP() << "the host refuses to broadcast, as macOS does without the Local Network permission";
    }
    ASSERT_TRUE(devices) << devices.error().message();
}
