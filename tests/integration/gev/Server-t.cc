#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <initializer_list>
#include <optional>
#include <thread>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Readiness.h"
#include "kickcam/bytes.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Device.h"
#include "kickcam/gev/Discovery.h"
#include "kickcam/gev/Server.h"
#include "gev/Bootstrap.h"
#include "gev/Gvcp.h"
#include "gev/Register32.h"
#include "gev/Socket.h"
#include "MemoryPort.h"
#include "StoppableThread.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::gev;

static_assert(Waitable<gev::Server>);

namespace
{
    constexpr uint32_t SPACE = bootstrap::MANUFACTURER_SPACE;
    constexpr uint32_t SPACE_SIZE = 0x1000;

    std::vector<uint8_t> words(std::initializer_list<uint32_t> values)
    {
        std::vector<uint8_t> bytes;
        for (uint32_t value : values)
        {
            bytes.resize(bytes.size() + 4);
            store<std::endian::big, uint32_t>(&bytes[bytes.size() - 4], value);
        }
        return bytes;
    }

    std::vector<uint8_t> bytes_of(std::span<uint8_t const> bytes)
    {
        return {bytes.begin(), bytes.end()};
    }

    ServerOptions options_on(Ipv4 address)
    {
        ServerOptions options;
        options.identity.info = {"KickCam", "Server", "0123456789abcdef", "2.2", "bench"};
        options.identity.control = {address, 0, 0};
        options.identity.netmask = {{255, 0, 0, 0}};
        options.identity.gateway = {{127, 0, 0, 254}};
        options.first_url = "Local:server.xml;A000;100";
        return options;
    }

    void command(Socket& from, Endpoint const& to, gvcp::Command command, uint16_t id, std::vector<uint8_t> const& payload)
    {
        gvcp::Packet packet;
        EXPECT_TRUE(from.send(to, gvcp::encode(packet, gvcp::ACK_REQUIRED, command, id, payload)));
    }

    bool serve_one(Server& server)
    {
        auto request = server.receive(steady_clock::now() + 100ms);
        if (not request)
        {
            return false;
        }
        Server::Answer const answer = server.answer(*request);
        EXPECT_TRUE(server.reply(answer.to, answer.datagram));
        return true;
    }
}

class ServerTest : public testing::Test
{
protected:
    void SetUp() override
    {
        // The device space starts at 0 in the port: it sees the GVCP addresses unchanged.
        port.memory.resize(SPACE + SPACE_SIZE);
        ServerOptions options = options_on({{127, 0, 0, 1}});
        options.identity.mac = {{0x02, 0x00, 0x00, 0x00, 0x00, 0x02}};
        ASSERT_NO_FATAL_FAILURE(open_server(options));
    }

    void open_server(ServerOptions const& options)
    {
        auto opened = Server::open(options, port);
        ASSERT_TRUE(opened) << opened.error().message();
        server = std::move(*opened);

        set_bootstrap(bootstrap::HEARTBEAT_TIMEOUT, 500);
    }

    void set_bootstrap(uint32_t address, uint32_t value)
    {
        store<std::endian::big, uint32_t>(&server->bootstrap()[address], value);
    }

    void start()
    {
        auto serve = [this](StoppableThread::Token stop)
        {
            while (not stop.stop_requested())
            {
                EXPECT_TRUE(server->poll(steady_clock::now() + 10ms));
            }
        };
        peer.emplace(serve);
    }

    void stop()
    {
        peer.reset();
    }

    void open(std::unique_ptr<gev::Device>& device)
    {
        auto opened = gev::Device::open(server->endpoint(), LOOPBACK_CONTROL);
        ASSERT_TRUE(opened) << opened.error().message();
        device = std::move(*opened);
    }

    Server::Answer send(Socket& from, uint8_t flags, gvcp::Command command, uint16_t id, std::span<uint8_t const> payload)
    {
        gvcp::Packet packet;
        EXPECT_TRUE(from.send(server->endpoint(), gvcp::encode(packet, flags, command, id, payload)));
        auto request = server->receive(steady_clock::now() + 1s);
        if (not request)
        {
            ADD_FAILURE() << request.error().message();
            return {};
        }
        return server->answer(*request);
    }

    // The answer stays valid until the next command.
    gvcp::Ack transact(Socket& from, gvcp::Command command, uint16_t id, std::vector<uint8_t> const& payload)
    {
        auto ack = gvcp::decode(send(from, gvcp::ACK_REQUIRED, command, id, payload).datagram);
        if (not ack)
        {
            ADD_FAILURE() << "no answer";
            return {};
        }
        EXPECT_EQ(ack->id, id);
        EXPECT_EQ(static_cast<uint16_t>(ack->answer), static_cast<uint16_t>(command) + 1);
        return *ack;
    }

    uint32_t load32(std::span<uint8_t const> bytes, std::size_t offset = 0)
    {
        return load<std::endian::big, uint32_t>(&bytes[offset]);
    }

    genapi::MemoryPort port;
    std::unique_ptr<Server> server;
    std::optional<StoppableThread> peer;
    std::unique_ptr<gev::Device> first;
    std::unique_ptr<gev::Device> second;
    Socket app = open_socket();
    Socket other = open_socket();
};

TEST_F(ServerTest, DiscoveryReportsTheIdentity)
{
    start();
    auto found = discover(server->endpoint(), 1s);
    ASSERT_TRUE(found) << found.error().message();
    EXPECT_EQ(found->info.vendor, "KickCam");
    EXPECT_EQ(found->info.model, "Server");
    EXPECT_EQ(found->info.serial, "0123456789abcdef");
    EXPECT_EQ(found->info.version, "2.2");
    EXPECT_EQ(found->info.user_name, "bench");
    EXPECT_EQ(found->mac, (MacAddress{{0x02, 0x00, 0x00, 0x00, 0x00, 0x02}}));
    EXPECT_EQ(found->netmask, (Ipv4{{255, 0, 0, 0}}));
    EXPECT_EQ(found->gateway, (Ipv4{{127, 0, 0, 254}}));
    EXPECT_EQ(found->control.port, server->endpoint().port);

    ASSERT_NO_FATAL_FAILURE(open(first));
    EXPECT_EQ(read32(*first, bootstrap::VERSION), 0x00020002u);
    std::array<uint8_t, bootstrap::URL_SIZE> url;
    ASSERT_TRUE(first->read(bootstrap::FIRST_URL, url));
    EXPECT_STREQ(reinterpret_cast<char const*>(url.data()), "Local:server.xml;A000;100");
}

TEST_F(ServerTest, AnswersDiscoveryByBroadcastFromAnotherSubnet)
{
    auto answer = send(app, gvcp::ACK_REQUIRED | gvcp::BROADCAST_ACK, gvcp::Command::discovery, 1, {});
    EXPECT_EQ(answer.to.address, (Ipv4{{127, 0, 0, 1}}));
    EXPECT_EQ(answer.to.port, app.port());
    auto ack = gvcp::decode(answer.datagram);
    ASSERT_TRUE(ack);
    EXPECT_EQ(ack->answer, gvcp::Command::discovery_ack);
    EXPECT_EQ(ack->payload.size(), bootstrap::DISCOVERY_SIZE);

    set_bootstrap(bootstrap::CURRENT_IP, 0xC0A8010A);
    set_bootstrap(bootstrap::CURRENT_NETMASK, 0xFFFFFF00);
    answer = send(app, gvcp::ACK_REQUIRED | gvcp::BROADCAST_ACK, gvcp::Command::discovery, 2, {});
    EXPECT_EQ(answer.to.address, (Ipv4{{255, 255, 255, 255}}));
    EXPECT_EQ(answer.to.port, app.port());

    answer = send(app, gvcp::ACK_REQUIRED, gvcp::Command::discovery, 3, {});
    EXPECT_EQ(answer.to.address, (Ipv4{{127, 0, 0, 1}}));

    EXPECT_TRUE(send(app, 0, gvcp::Command::discovery, 4, {}).datagram.empty());
}

TEST_F(ServerTest, ReadsAndWritesTheDeviceSpace)
{
    start();
    ASSERT_NO_FATAL_FAILURE(open(first));
    ASSERT_TRUE(first->take_control(false));

    std::array<uint8_t, 4> const value{0xCA, 0xFE, 0xBE, 0xEF};
    EXPECT_TRUE(first->write(SPACE, value));
    std::array<uint8_t, 4> read;
    EXPECT_TRUE(first->read(SPACE, read));
    EXPECT_EQ(read, value);

    auto const block = pattern(gvcp::MAX_MEMORY_BLOCK);
    EXPECT_TRUE(first->write(SPACE + 0x100, block));
    std::vector<uint8_t> back(block.size());
    EXPECT_TRUE(first->read(SPACE + 0x100, back));
    EXPECT_EQ(back, block);

    EXPECT_EQ(error_of(first->read(SPACE + SPACE_SIZE, read)), Errc::invalid_address);
    EXPECT_EQ(error_of(first->write(bootstrap::VERSION, value)), Errc::write_protect);

    first.reset();
    stop();
    EXPECT_EQ(port.load(SPACE, 4), (std::vector<uint8_t>{0xCA, 0xFE, 0xBE, 0xEF}));
    EXPECT_EQ(port.load(SPACE + 0x100, block.size()), block);
}

TEST_F(ServerTest, ServesMemoryBlocksUpToAPacket)
{
    ASSERT_EQ(transact(app, gvcp::Command::write_reg, 1, words({bootstrap::CCP, bootstrap::CCP_CONTROL})).status, 0);

    auto const block = pattern(gvcp::MAX_MEMORY_BLOCK);
    auto payload = words({SPACE});
    payload.insert(payload.end(), block.begin(), block.end());
    auto ack = transact(app, gvcp::Command::write_mem, 2, payload);
    EXPECT_EQ(ack.status, 0);
    EXPECT_EQ(bytes_of(ack.payload), words({gvcp::MAX_MEMORY_BLOCK}));
    EXPECT_EQ(port.load(SPACE, block.size()), block);

    ack = transact(app, gvcp::Command::read_mem, 3, words({SPACE, gvcp::MAX_MEMORY_BLOCK}));
    EXPECT_EQ(ack.status, 0);
    ASSERT_EQ(ack.payload.size(), 4 + block.size());
    EXPECT_EQ(load32(ack.payload), SPACE);
    EXPECT_EQ(bytes_of(ack.payload.subspan(4)), block);

    ack = transact(app, gvcp::Command::read_mem, 4, words({SPACE, gvcp::MAX_MEMORY_BLOCK + 4}));
    EXPECT_EQ(ack.status, gvcp::status::INVALID_PARAMETER);
    EXPECT_TRUE(ack.payload.empty());

    ack = transact(app, gvcp::Command::read_mem, 5, words({SPACE - 4, 8}));
    EXPECT_EQ(ack.status, 0);
    EXPECT_EQ(bytes_of(ack.payload.subspan(4)), (std::vector<uint8_t>{0, 0, 0, 0, block[0], block[1], block[2], block[3]}));
}

TEST_F(ServerTest, ConcatenatesRegisterAccess)
{
    auto ack = transact(app, gvcp::Command::write_reg, 1, words({bootstrap::CCP, bootstrap::CCP_CONTROL, SPACE, 0x11111111, SPACE + 4, 0x22222222, bootstrap::HEARTBEAT_TIMEOUT, 1000}));
    EXPECT_EQ(ack.status, 0);
    EXPECT_EQ(bytes_of(ack.payload), words({4}));
    EXPECT_EQ(port.load(SPACE, 8), words({0x11111111, 0x22222222}));

    ack = transact(app, gvcp::Command::read_reg, 2, words({SPACE, SPACE + 4, bootstrap::HEARTBEAT_TIMEOUT, bootstrap::VERSION}));
    EXPECT_EQ(ack.status, 0);
    EXPECT_EQ(bytes_of(ack.payload), words({0x11111111, 0x22222222, 1000, 0x00020002}));

    ack = transact(app, gvcp::Command::write_reg, 3, words({SPACE + 8, 0x33333333, bootstrap::VERSION, 1, SPACE + 12, 0x44444444}));
    EXPECT_EQ(ack.status, gvcp::status::WRITE_PROTECT);
    EXPECT_EQ(bytes_of(ack.payload), words({1}));
    EXPECT_EQ(port.load(SPACE + 8, 8), words({0x33333333, 0}));

    ack = transact(app, gvcp::Command::read_reg, 4, words({SPACE, SPACE + 2, SPACE + 4}));
    EXPECT_EQ(ack.status, gvcp::status::BAD_ALIGNMENT);
    EXPECT_EQ(bytes_of(ack.payload), words({0x11111111}));

    ack = transact(app, gvcp::Command::write_reg, 5, words({bootstrap::HEARTBEAT_TIMEOUT, 100}));
    EXPECT_EQ(ack.status, 0);
    EXPECT_EQ(load32(server->bootstrap(), bootstrap::HEARTBEAT_TIMEOUT), 500u);
}

TEST_F(ServerTest, ReportsWhatFails)
{
    ASSERT_EQ(transact(app, gvcp::Command::write_reg, 1, words({bootstrap::CCP, bootstrap::CCP_CONTROL})).status, 0);

    EXPECT_EQ(transact(app, gvcp::Command::read_mem, 2, words({SPACE + 2, 4})).status, gvcp::status::BAD_ALIGNMENT);
    EXPECT_EQ(transact(app, gvcp::Command::read_mem, 3, words({SPACE, 6})).status, gvcp::status::BAD_ALIGNMENT);
    EXPECT_EQ(transact(app, gvcp::Command::write_mem, 4, words({SPACE + 2, 0})).status, gvcp::status::BAD_ALIGNMENT);

    auto ack = transact(app, gvcp::Command::read_mem, 5, words({SPACE + SPACE_SIZE, 4}));
    EXPECT_EQ(ack.status, gvcp::status::INVALID_ADDRESS);
    EXPECT_TRUE(ack.payload.empty());
    EXPECT_EQ(transact(app, gvcp::Command::read_mem, 6, words({0xFFFFFFFC, 8})).status, gvcp::status::INVALID_ADDRESS);

    EXPECT_EQ(transact(app, gvcp::Command::write_reg, 7, words({bootstrap::MAC_LOW, 0})).status, gvcp::status::WRITE_PROTECT);
    ack = transact(app, gvcp::Command::read_reg, 8, words({0x0980}));
    EXPECT_EQ(ack.status, 0);
    EXPECT_EQ(bytes_of(ack.payload), words({0}));

    port.failure = Errc::busy;
    EXPECT_EQ(transact(app, gvcp::Command::read_reg, 9, words({SPACE})).status, gvcp::status::BUSY);
    port.failure = std::make_error_code(std::errc::io_error);
    EXPECT_EQ(transact(app, gvcp::Command::write_reg, 10, words({SPACE, 1})).status, gvcp::status::ERROR);
    port.failure = {};

    EXPECT_EQ(transact(app, static_cast<gvcp::Command>(0x0100), 11, words({0, 0, 1})).status, gvcp::status::NOT_IMPLEMENTED);

    gvcp::Packet packet;
    auto const datagram = gvcp::encode(packet, gvcp::ACK_REQUIRED, gvcp::Command::read_reg, 12, words({SPACE, SPACE + 4}));
    ASSERT_TRUE(app.send(server->endpoint(), datagram.first(datagram.size() - 4)));
    auto request = server->receive(steady_clock::now() + 1s);
    ASSERT_TRUE(request);
    auto truncated = gvcp::decode(server->answer(*request).datagram);
    ASSERT_TRUE(truncated);
    EXPECT_EQ(truncated->status, gvcp::status::INVALID_HEADER);

    EXPECT_TRUE(send(app, gvcp::ACK_REQUIRED, gvcp::Command::force_ip, 13, std::vector<uint8_t>(56)).datagram.empty());
}

TEST_F(ServerTest, GrantsControlToOneApplication)
{
    start();
    ASSERT_NO_FATAL_FAILURE(open(first));
    ASSERT_NO_FATAL_FAILURE(open(second));
    std::array<uint8_t, 4> data{};

    EXPECT_EQ(error_of(first->write(SPACE, data)), Errc::access_denied);

    ASSERT_TRUE(first->take_control(true));
    EXPECT_EQ(error_of(second->read(SPACE, data)), Errc::access_denied);
    EXPECT_EQ(error_of(second->take_control(false)), Errc::access_denied);

    ASSERT_TRUE(first->take_control(false));
    EXPECT_TRUE(second->read(SPACE, data));
    EXPECT_EQ(error_of(second->write(SPACE, data)), Errc::access_denied);
    EXPECT_EQ(error_of(second->take_control(true)), Errc::access_denied);
    EXPECT_TRUE(first->write(SPACE, data));

    ASSERT_TRUE(first->release_control());
    ASSERT_TRUE(second->take_control(true));
    EXPECT_EQ(error_of(first->read(SPACE, data)), Errc::access_denied);
}

TEST_F(ServerTest, HeartbeatKeepsControl)
{
    start();
    ASSERT_NO_FATAL_FAILURE(open(first));
    ASSERT_NO_FATAL_FAILURE(open(second));
    ASSERT_TRUE(first->take_control(false));

    auto const end = steady_clock::now() + 1200ms;
    while (steady_clock::now() < end)
    {
        ASSERT_TRUE(first->heartbeat());
        std::this_thread::sleep_for(50ms);
    }
    EXPECT_EQ(error_of(second->take_control(false)), Errc::access_denied);
}

TEST_F(ServerTest, ControlExpiresWithoutHeartbeat)
{
    start();
    ASSERT_NO_FATAL_FAILURE(open(first));
    ASSERT_NO_FATAL_FAILURE(open(second));
    ASSERT_TRUE(first->take_control(false));

    std::this_thread::sleep_for(700ms);
    EXPECT_EQ(error_of(first->heartbeat()), Errc::access_denied);
    EXPECT_TRUE(second->take_control(false));
}

TEST_F(ServerTest, ALateCommandDoesNotReviveAnExpiredControl)
{
    ASSERT_EQ(transact(app, gvcp::Command::write_reg, 1, words({bootstrap::CCP, bootstrap::CCP_CONTROL})).status, 0);

    auto send_late = [this]
    {
        std::this_thread::sleep_for(700ms);
        gvcp::Packet packet;
        EXPECT_TRUE(app.send(server->endpoint(), gvcp::encode(packet, gvcp::ACK_REQUIRED, gvcp::Command::write_reg, 2, words({SPACE, 1}))));
    };
    StoppableThread late{send_late};
    auto request = server->receive(steady_clock::now() + 2s);
    ASSERT_TRUE(request) << request.error().message();
    auto ack = gvcp::decode(server->answer(*request).datagram);
    ASSERT_TRUE(ack);
    EXPECT_EQ(ack->status, gvcp::status::ACCESS_DENIED);
    EXPECT_EQ(transact(other, gvcp::Command::write_reg, 3, words({bootstrap::CCP, bootstrap::CCP_CONTROL})).status, 0);
}

TEST_F(ServerTest, OwnerDropsControlByClearingCcp)
{
    ASSERT_EQ(transact(app, gvcp::Command::write_reg, 1, words({bootstrap::CCP, bootstrap::CCP_EXCLUSIVE})).status, 0);
    set_bootstrap(bootstrap::CCP, 0);
    EXPECT_EQ(transact(other, gvcp::Command::write_reg, 1, words({bootstrap::CCP, bootstrap::CCP_CONTROL})).status, 0);
}

TEST_F(ServerTest, ReadinessWakesForCommandsAndControlExpiry)
{
    std::array<bool, 1> ready{};
    EXPECT_GE(polled(*server), 0);
    EXPECT_EQ(readiness(*server).due, steady_clock::time_point::max());

    gvcp::Packet packet;
    ASSERT_TRUE(app.send(server->endpoint(), gvcp::encode(packet, gvcp::ACK_REQUIRED, gvcp::Command::write_reg, 1, words({bootstrap::CCP, bootstrap::CCP_CONTROL}))));
    std::array const commanded{readiness(*server)};
    ASSERT_TRUE(wait_any(commanded, ready, steady_clock::now() + 1s));
    ASSERT_TRUE(ready[0]);
    auto const granted = steady_clock::now();
    ASSERT_TRUE(server->poll(granted));
    EXPECT_GT(readiness(*server).due, granted);
    EXPECT_LE(readiness(*server).due, steady_clock::now() + 500ms);

    set_bootstrap(bootstrap::GVCP_CONFIGURATION, bootstrap::CONFIGURATION_HEARTBEAT_DISABLE);
    EXPECT_EQ(readiness(*server).due, steady_clock::time_point::max());
    set_bootstrap(bootstrap::GVCP_CONFIGURATION, 0);

    std::array const controlling{readiness(*server)};
    ASSERT_TRUE(wait_any(controlling, ready, steady_clock::now() + 2s));
    ASSERT_TRUE(ready[0]);
    EXPECT_GE(steady_clock::now() - granted, 500ms);
    ASSERT_TRUE(server->poll(steady_clock::now()));
    EXPECT_EQ(readiness(*server).due, steady_clock::time_point::max());
    EXPECT_EQ(transact(other, gvcp::Command::write_reg, 2, words({bootstrap::CCP, bootstrap::CCP_CONTROL})).status, 0);

    set_bootstrap(bootstrap::CCP, 0);
    EXPECT_EQ(readiness(*server).due, steady_clock::time_point::min());
}

TEST_F(ServerTest, HeartbeatDisableLastsUntilControlCloses)
{
    start();
    ASSERT_NO_FATAL_FAILURE(open(first));
    ASSERT_NO_FATAL_FAILURE(open(second));
    ASSERT_TRUE(first->take_control(false));

    ASSERT_TRUE(write32(*first, bootstrap::GVCP_CONFIGURATION, bootstrap::CONFIGURATION_HEARTBEAT_DISABLE));
    std::this_thread::sleep_for(700ms);
    EXPECT_EQ(error_of(second->take_control(false)), Errc::access_denied);

    ASSERT_TRUE(first->release_control());
    EXPECT_EQ(read32(*second, bootstrap::GVCP_CONFIGURATION), 0u);
}

TEST_F(ServerTest, ClosingControlReturnsToLegacyBlockIds)
{
    ASSERT_EQ(transact(app, gvcp::Command::write_reg, 1, words({bootstrap::CCP, bootstrap::CCP_CONTROL,
                                                                bootstrap::STREAMING_CONFIGURATION, bootstrap::STREAMING_EXTENDED_IDS})).status, 0);
    EXPECT_EQ(load32(server->bootstrap(), bootstrap::STREAMING_CONFIGURATION), bootstrap::STREAMING_EXTENDED_IDS);
    ASSERT_EQ(transact(app, gvcp::Command::write_reg, 2, words({bootstrap::CCP, 0})).status, 0);
    EXPECT_EQ(load32(server->bootstrap(), bootstrap::STREAMING_CONFIGURATION), 0u);
}

TEST_F(ServerTest, AnswersARetransmissionWithoutExecutingAgain)
{
    ASSERT_EQ(transact(app, gvcp::Command::write_reg, 7, words({bootstrap::CCP, bootstrap::CCP_CONTROL})).status, 0);

    auto payload = words({SPACE, 0x01020304});
    auto const written = bytes_of(send(app, gvcp::ACK_REQUIRED, gvcp::Command::write_mem, 8, payload).datagram);
    port.store(SPACE, {9});
    EXPECT_EQ(bytes_of(send(app, gvcp::ACK_REQUIRED, gvcp::Command::write_mem, 8, payload).datagram), written);
    EXPECT_EQ(port.load(SPACE, 4), (std::vector<uint8_t>{9, 2, 3, 4}));

    int const reads = port.reads;
    auto const read = bytes_of(send(app, gvcp::ACK_REQUIRED, gvcp::Command::read_mem, 9, words({SPACE, 4})).datagram);
    port.store(SPACE, {7});
    EXPECT_EQ(bytes_of(send(app, gvcp::ACK_REQUIRED, gvcp::Command::read_mem, 9, words({SPACE, 4})).datagram), read);
    EXPECT_EQ(port.reads, reads + 1);

    auto ack = transact(other, gvcp::Command::read_mem, 9, words({SPACE, 4}));
    EXPECT_EQ(bytes_of(ack.payload.subspan(4)), (std::vector<uint8_t>{7, 2, 3, 4}));
    EXPECT_EQ(transact(app, gvcp::Command::read_mem, 10, words({SPACE, 4})).status, 0);
    EXPECT_EQ(port.reads, reads + 3);

    // Only retransmissions sustain control beyond the 500 ms lease.
    std::this_thread::sleep_for(250ms);
    send(app, gvcp::ACK_REQUIRED, gvcp::Command::read_mem, 10, words({SPACE, 4}));
    std::this_thread::sleep_for(300ms);
    EXPECT_EQ(transact(other, gvcp::Command::write_reg, 11, words({bootstrap::CCP, bootstrap::CCP_CONTROL})).status, gvcp::status::ACCESS_DENIED);
}

TEST_F(ServerTest, AHeartbeatWaitingInTheSocketKeepsControl)
{
    ASSERT_EQ(transact(app, gvcp::Command::write_reg, 1, words({bootstrap::CCP, bootstrap::CCP_CONTROL})).status, 0);
    std::this_thread::sleep_for(250ms);
    command(app, server->endpoint(), gvcp::Command::read_reg, 2, words({bootstrap::CCP}));
    std::this_thread::sleep_for(350ms);
    auto request = server->receive(steady_clock::now());
    ASSERT_TRUE(request) << request.error().message();
    auto ack = gvcp::decode(server->answer(*request).datagram);
    ASSERT_TRUE(ack);
    EXPECT_EQ(ack->status, 0);
    EXPECT_EQ(server->control_closures(), 0u);
}

TEST_F(ServerTest, CountsControlClosures)
{
    ASSERT_EQ(transact(app, gvcp::Command::write_reg, 1, words({bootstrap::CCP, bootstrap::CCP_CONTROL})).status, 0);
    ASSERT_EQ(transact(app, gvcp::Command::write_reg, 2, words({bootstrap::CCP, 0, bootstrap::CCP, bootstrap::CCP_CONTROL})).status, 0);
    EXPECT_EQ(server->control_closures(), 1u);
    ASSERT_EQ(transact(app, gvcp::Command::write_reg, 3, words({bootstrap::CCP, 0})).status, 0);
    EXPECT_EQ(server->control_closures(), 2u);
    ASSERT_EQ(transact(other, gvcp::Command::write_reg, 4, words({bootstrap::CCP, 0})).status, 0);
    EXPECT_EQ(server->control_closures(), 2u);

    ASSERT_EQ(transact(app, gvcp::Command::write_reg, 5, words({bootstrap::CCP, bootstrap::CCP_CONTROL})).status, 0);
    std::this_thread::sleep_for(600ms);
    EXPECT_EQ(error_of(server->receive(steady_clock::now())), Errc::timeout);
    EXPECT_EQ(server->control_closures(), 3u);
}

TEST_F(ServerTest, LatchesTheTimestamp)
{
    ASSERT_EQ(transact(app, gvcp::Command::write_reg, 1, words({bootstrap::CCP, bootstrap::CCP_CONTROL})).status, 0);
    auto const before = static_cast<uint64_t>(duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count());
    ASSERT_EQ(transact(app, gvcp::Command::write_reg, 2, words({bootstrap::TIMESTAMP_CONTROL, bootstrap::TIMESTAMP_LATCH | 1})).status, 0);
    auto const after = static_cast<uint64_t>(duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count());
    auto ack = transact(app, gvcp::Command::read_reg, 3, words({bootstrap::TIMESTAMP_VALUE_HIGH, bootstrap::TIMESTAMP_VALUE_LOW}));
    uint64_t const latched = (uint64_t{load32(ack.payload)} << 32) | load32(ack.payload, 4);
    EXPECT_GE(latched, before);
    EXPECT_LE(latched, after);
    std::this_thread::sleep_for(1ms);
    EXPECT_EQ(load32(transact(app, gvcp::Command::read_reg, 4, words({bootstrap::TIMESTAMP_VALUE_LOW})).payload), static_cast<uint32_t>(latched));
}

TEST_F(ServerTest, ReportsAPersistentIpAndItsOptions)
{
    ServerOptions options = options_on({{127, 0, 0, 1}});
    options.extended_ids_only = true;
    options.pending_timeout = 750ms;
    ASSERT_NO_FATAL_FAILURE(open_server(options));
    auto ack = transact(app, gvcp::Command::read_reg, 1, words({bootstrap::MAC_HIGH, bootstrap::MAC_LOW, bootstrap::INTERFACE_CAPABILITY, bootstrap::INTERFACE_CONFIGURATION,
                                                                bootstrap::PERSISTENT_IP, bootstrap::PERSISTENT_NETMASK, bootstrap::PERSISTENT_GATEWAY,
                                                                bootstrap::PENDING_TIMEOUT, bootstrap::STREAMING_CAPABILITY, bootstrap::STREAMING_CONFIGURATION}));
    EXPECT_EQ(bytes_of(ack.payload), words({0x0200, 0x7F000001, 0x7, 0x5, 0x7F000001, 0xFF000000, 0x7F0000FE, 750, bootstrap::STREAMING_SCSP, bootstrap::STREAMING_EXTENDED_IDS}));

    ASSERT_EQ(transact(app, gvcp::Command::write_reg, 2, words({bootstrap::CCP, bootstrap::CCP_CONTROL, bootstrap::STREAMING_CONFIGURATION, 0})).status, 0);
    EXPECT_EQ(load32(server->bootstrap(), bootstrap::STREAMING_CONFIGURATION), bootstrap::STREAMING_EXTENDED_IDS);
}

TEST_F(ServerTest, LeavesACommandFromPortZeroUnanswered)
{
    Endpoint const from{{{127, 0, 0, 1}}, 0, 0};
    gvcp::Packet packet;
    auto datagram = gvcp::encode(packet, gvcp::ACK_REQUIRED, gvcp::Command::read_reg, 1, words({bootstrap::VERSION}));
    EXPECT_TRUE(server->answer({datagram, from, from.address}).datagram.empty());
    datagram = gvcp::encode(packet, gvcp::ACK_REQUIRED, gvcp::Command::discovery, 2, {});
    EXPECT_TRUE(server->answer({datagram, from, from.address}).datagram.empty());
}

TEST_F(ServerTest, DatagramsThatAreNoCommandEndAWaitAtItsDeadline)
{
    std::array<uint8_t, 4> const garbage{1, 2, 3, 4};
    for (int i = 0; i < 100; ++i)
    {
        ASSERT_TRUE(app.send(server->endpoint(), garbage));
    }
    command(app, server->endpoint(), gvcp::Command::read_reg, 1, words({bootstrap::VERSION}));
    EXPECT_EQ(error_of(server->receive(steady_clock::time_point{})), Errc::timeout);
    auto request = server->receive(steady_clock::now() + 1s);
    ASSERT_TRUE(request) << request.error().message();
    EXPECT_EQ(gvcp::decode_command(request->datagram)->command, gvcp::Command::read_reg);
}

TEST_F(ServerTest, PollHandlesABoundedBatchPastItsDeadline)
{
    for (uint16_t id = 1; id <= 20; ++id)
    {
        command(app, server->endpoint(), gvcp::Command::read_reg, id, words({bootstrap::VERSION}));
    }
    ASSERT_TRUE(server->poll(steady_clock::time_point::min()));
    gvcp::Packet answer;
    int answers = 0;
    while (app.receive(answer, steady_clock::now() + 50ms))
    {
        ++answers;
    }
    EXPECT_EQ(answers, 8);
}

TEST_F(ServerTest, TheEarliestDeadlineDoesNotWait)
{
    // Ends the wait if the deadline is taken for a distant one.
    auto send_late = [this]
    {
        std::this_thread::sleep_for(500ms);
        command(other, server->endpoint(), gvcp::Command::discovery, 1, {});
    };
    StoppableThread late{send_late};
    auto const before = steady_clock::now();
    EXPECT_EQ(error_of(server->receive(steady_clock::time_point::min())), Errc::timeout);
    EXPECT_LT(steady_clock::now() - before, 400ms);
}

// Linux routes 127/8 to loopback. macOS needs aliases such as ifconfig lo0 alias 127.0.0.2.
TEST(Servers, TwoAddressesShareThePort)
{
    genapi::MemoryPort port;
    std::vector<std::unique_ptr<Server>> servers;
    uint16_t shared = 0;
    for (uint8_t host : {2, 3})
    {
        ServerOptions options = options_on({{127, 0, 0, host}});
        options.identity.control.port = shared;
        auto opened = Server::open(options, port);
        if (not opened and opened.error() == std::errc::address_not_available)
        {
            GTEST_SKIP() << "127.0.0.2 and 127.0.0.3 are not local addresses";
        }
        ASSERT_TRUE(opened) << opened.error().message();
        servers.push_back(std::move(*opened));
        shared = servers.back()->endpoint().port;
    }
    Socket app = open_socket();
    gvcp::Packet buffer;

    command(app, {{{127, 255, 255, 255}}, shared, 0}, gvcp::Command::discovery, 1, {});
    for (auto const& server : servers)
    {
        ASSERT_TRUE(serve_one(*server));
        auto received = app.receive(buffer, steady_clock::now() + 1s);
        ASSERT_TRUE(received);
        EXPECT_EQ(received->from.address, server->endpoint().address);
        EXPECT_EQ(received->from.port, shared);
        auto ack = gvcp::decode(std::span{buffer}.first(received->size));
        ASSERT_TRUE(ack);
        EXPECT_TRUE(std::ranges::equal(ack->payload.subspan(bootstrap::MAC_LOW, 4), server->endpoint().address.bytes));
    }

    command(app, {{{127, 0, 0, 9}}, shared, 0}, gvcp::Command::discovery, 2, {});
    for (auto const& server : servers)
    {
        EXPECT_FALSE(serve_one(*server));
    }

    for (auto const& server : servers)
    {
        command(app, server->endpoint(), gvcp::Command::write_reg, 3, words({bootstrap::CCP, bootstrap::CCP_CONTROL, bootstrap::SCDA, 0x7F000001, bootstrap::SCP, app.port(),
                                                                             bootstrap::SCPS, bootstrap::SCPS_FIRE_TEST_PACKET | 576}));
        ASSERT_TRUE(serve_one(*server));
        std::vector<uint8_t> datagram(UINT16_MAX);
        for (int i = 0; i < 2; ++i)
        {
            auto received = app.receive(datagram, steady_clock::now() + 1s);
            ASSERT_TRUE(received);
            EXPECT_EQ(received->from.address, server->endpoint().address);
        }
    }
}

TEST_F(ServerTest, SetsThePriorityAndDscpOfTheStreamChannel)
{
    ServerOptions options = options_on({{127, 0, 0, 1}});
    options.dscp = 46;
#if defined(__linux__)
    options.priority = 5;
#endif
    ASSERT_NO_FATAL_FAILURE(open_server(options));
    auto const stream_port = load<std::endian::big, uint32_t>(&server->bootstrap()[bootstrap::SCSP]);

    int stream = -1;
    for (int fd = 0; fd < 1024 and stream < 0; ++fd)
    {
        sockaddr_in bound{};
        socklen_t size = sizeof(bound);
        if (::getsockname(fd, reinterpret_cast<sockaddr*>(&bound), &size) == 0 and bound.sin_family == AF_INET and ntohs(bound.sin_port) == stream_port)
        {
            stream = fd;
        }
    }
    ASSERT_GE(stream, 0);
    int value = 0;
    socklen_t size = sizeof(value);
    ASSERT_EQ(::getsockopt(stream, IPPROTO_IP, IP_TOS, &value, &size), 0);
    EXPECT_EQ(value, 46 << 2);
#if defined(__linux__)
    ASSERT_EQ(::getsockopt(stream, SOL_SOCKET, SO_PRIORITY, &value, &size), 0);
    EXPECT_EQ(value, 5);
#else
    options.priority = 5;
    EXPECT_EQ(error_of(Server::open(options, port)), Errc::not_implemented);
#endif
}
