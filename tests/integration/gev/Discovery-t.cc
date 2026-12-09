#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <thread>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Discovery.h"
#include "kickcam/gev/Network.h"
#include "kickcam/gev/Server.h"
#include "gev/Gvcp.h"
#include "gev/Socket.h"
#include "FakeDevice.h"
#include "MemoryPort.h"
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

TEST(Discovery, EndsAtItsTimeoutWhileDatagramsKeepArriving)
{
    auto responder = Socket::open(0);
    ASSERT_TRUE(responder);
    std::atomic<uint16_t> port{0};
    auto listen = [&]
    {
        std::array<uint8_t, gvcp::MAX_PACKET> buffer{};
        auto request = responder->receive(buffer, steady_clock::now() + 1s);
        ASSERT_TRUE(request);
        port = request->from.port;
    };
    // Several senders keep the receive queue from ever emptying.
    auto flood = [&](StoppableThread::Token stop)
    {
        auto from = Socket::open(0);
        ASSERT_TRUE(from);
        std::array<uint8_t, 4> const garbage{1, 2, 3, 4};
        auto const end = steady_clock::now() + 3s;
        while (not stop.stop_requested() and steady_clock::now() < end)
        {
            if (port != 0)
            {
                std::ignore = from->send({{{127, 0, 0, 1}}, port, 0}, garbage);
            }
        }
    };
    StoppableThread listener{listen};
    std::vector<std::unique_ptr<StoppableThread>> flooders;
    for (int i = 0; i < 4; ++i)
    {
        flooders.push_back(std::make_unique<StoppableThread>(flood));
    }

    auto const start = steady_clock::now();
    auto found = discover({{{127, 0, 0, 1}}, responder->port(), 0}, 100ms);
    EXPECT_LT(steady_clock::now() - start, 1s);
    ASSERT_FALSE(found);
    EXPECT_EQ(found.error(), Errc::timeout);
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

// Requires 10.254.0.101/24 and 10.254.0.102/24 on one interface behind a veth pair in a network namespace.
TEST(Discovery, FindsTwoServersOnOneInterface)
{
    std::array<Ipv4, 2> const addresses{{{{10, 254, 0, 101}}, {{10, 254, 0, 102}}}};
    auto found = interfaces();
    ASSERT_TRUE(found) << found.error().message();
    genapi::MemoryPort port;
    std::vector<std::unique_ptr<Server>> servers;
    for (Interface const& interface : *found)
    {
        for (InterfaceAddress const& assigned : interface.addresses)
        {
            if (std::ranges::find(addresses, assigned.address) == addresses.end())
            {
                continue;
            }
            EXPECT_GE(interface.mtu, 576u);
            ServerOptions options;
            options.identity.control = {assigned.address, GVCP_PORT, interface.index};
            options.identity.netmask = assigned.netmask;
            auto opened = Server::open(options, port);
            ASSERT_TRUE(opened) << opened.error().message();
            servers.push_back(std::move(*opened));
        }
    }
    if (servers.size() != addresses.size())
    {
        GTEST_SKIP() << "10.254.0.101 and 10.254.0.102 are not local addresses";
    }
    auto serve = [&servers](StoppableThread::Token stop)
    {
        while (not stop.stop_requested())
        {
            for (auto const& server : servers)
            {
                EXPECT_TRUE(server->poll(steady_clock::now() + 1ms));
            }
        }
    };
    StoppableThread peer{serve};

    auto devices = discover(500ms);
    ASSERT_TRUE(devices) << devices.error().message();
    std::size_t matched = 0;
    for (Discovered const& device : *devices)
    {
        auto const& ip = device.control.address.bytes;
        if (std::ranges::find(addresses, device.control.address) != addresses.end())
        {
            ++matched;
            EXPECT_EQ(device.control.port, GVCP_PORT);
            EXPECT_EQ(device.mac, (MacAddress{{0x02, 0x00, ip[0], ip[1], ip[2], ip[3]}}));
        }
    }
    EXPECT_EQ(matched, addresses.size());
}
