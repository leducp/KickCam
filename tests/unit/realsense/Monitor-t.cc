#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <functional>
#include <vector>

#include "kickcam/bytes.h"
#include "kickcam/duration.h"
#include "realsense/Monitor.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::realsense;
using testing::ElementsAre;

namespace
{
    bool locked(std::string const& path)
    {
        int const fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
        struct flock probe{};
        probe.l_type = F_WRLCK;
        probe.l_whence = SEEK_SET;
        int const status = ::fcntl(fd, F_OFD_GETLK, &probe);
        ::close(fd);
        return status == 0 and probe.l_type != F_UNLCK;
    }

    struct FakeMonitor
    {
        FakeMonitor(std::string lock)
            : lock_{std::move(lock)}
        {
        }

        Query query()
        {
            return std::bind_front(&FakeMonitor::transfer, this);
        }

        result<void> transfer(uint8_t unit, uint8_t selector, uint8_t request, std::span<uint8_t> data)
        {
            EXPECT_EQ(unit, DEPTH_UNIT);
            EXPECT_EQ(selector, selector::HARDWARE_MONITOR);
            EXPECT_EQ(data.size(), 1024u);
            held.push_back(locked(lock_));
            if (failure)
            {
                return std::unexpected(failure);
            }
            if (request == request::SET_CUR)
            {
                sent.assign(data.begin(), data.end());
                ++sets;
                return {};
            }
            if (busy > 0)
            {
                --busy;
                return std::unexpected(std::make_error_code(std::errc::device_or_resource_busy));
            }
            std::ranges::copy(reply, data.begin());
            return {};
        }

        // The device's answer: the opcode echo, data, and its size at byte 1020.
        void answer(uint32_t echo, std::vector<uint8_t> const& data, uint32_t size)
        {
            reply.fill(0);
            store<std::endian::little>(&reply[0], echo);
            std::ranges::copy(data, reply.begin() + 4);
            store<std::endian::little>(&reply[1020], size);
        }

        std::vector<uint8_t> sent;
        std::array<uint8_t, 1024> reply{};
        std::vector<bool> held;
        int busy{0};
        int sets{0};
        std::error_code failure;

    private:
        std::string lock_;
    };
}

class RealSenseMonitor : public testing::Test
{
protected:
    TemporaryFile lock;
    FakeMonitor device{lock.path()};
    Monitor monitor{device.query(), lock.fd()};
};

class RealSenseMonitorDeathTest : public RealSenseMonitor
{
};

TEST_F(RealSenseMonitor, CommandIsTheProtocolHeaderPaddedToTheBuffer)
{
    device.answer(opcode::GETINTCAL, {}, 0);
    ASSERT_TRUE(monitor.send({opcode::GETINTCAL, COEFFICIENTS_TABLE, 0, 0, 0}));
    ASSERT_EQ(device.sent.size(), 1024u);
    std::vector<uint8_t> const header(device.sent.begin(), device.sent.begin() + 24);
    EXPECT_THAT(header, ElementsAre(0x14, 0x00, 0xAB, 0xCD, 0x15, 0, 0, 0, 0x19, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0));
    EXPECT_TRUE(std::all_of(device.sent.begin() + 24, device.sent.end(), [](uint8_t byte) { return byte == 0; }));
}

TEST_F(RealSenseMonitor, ReplyDataFollowsTheOpcodeEcho)
{
    device.answer(opcode::UAMG, {1, 2, 3}, 2);
    auto reply = monitor.send({opcode::UAMG, 0, 0, 0, 0});
    ASSERT_TRUE(reply);
    EXPECT_THAT(*reply, ElementsAre(1, 2));
}

TEST_F(RealSenseMonitor, TheLockIsHeldAroundThePairOnly)
{
    device.answer(opcode::GVD, {}, 0);
    ASSERT_TRUE(monitor.send({opcode::GVD, 0, 0, 0, 0}));
    EXPECT_THAT(device.held, ElementsAre(true, true));
    EXPECT_FALSE(locked(lock.path()));
}

TEST_F(RealSenseMonitor, AReplyNotReadyKeepsTheLockAndTheSameCommandOnlyReadsIt)
{
    device.answer(opcode::GVD, {7}, 1);
    device.busy = 1;
    auto const before = steady_clock::now();
    EXPECT_EQ(error_of(monitor.send({opcode::GVD, 0, 0, 0, 0})), Errc::busy);
    EXPECT_GE(monitor.ready_at(), before + 60ms);
    EXPECT_TRUE(locked(lock.path()));
    auto reply = monitor.send({opcode::GVD, 0, 0, 0, 0});
    ASSERT_TRUE(reply);
    EXPECT_THAT(*reply, ElementsAre(7));
    EXPECT_EQ(device.sets, 1);
    EXPECT_THAT(device.held, ElementsAre(true, true, true));
    EXPECT_FALSE(locked(lock.path()));
}

TEST_F(RealSenseMonitor, AnotherCommandReplacesAPendingOne)
{
    device.busy = 1;
    EXPECT_EQ(error_of(monitor.send({opcode::GVD, 0, 0, 0, 0})), Errc::busy);
    device.answer(opcode::UAMG, {1}, 1);
    auto reply = monitor.send({opcode::UAMG, 0, 0, 0, 0});
    ASSERT_TRUE(reply);
    EXPECT_THAT(*reply, ElementsAre(1));
    EXPECT_EQ(device.sets, 2);
    EXPECT_FALSE(locked(lock.path()));
}

TEST_F(RealSenseMonitor, AFailedReadReleasesTheLock)
{
    device.busy = 1;
    EXPECT_EQ(error_of(monitor.send({opcode::GVD, 0, 0, 0, 0})), Errc::busy);
    device.failure = std::make_error_code(std::errc::io_error);
    EXPECT_EQ(error_of(monitor.send({opcode::GVD, 0, 0, 0, 0})), std::errc::io_error);
    EXPECT_FALSE(locked(lock.path()));
}

TEST_F(RealSenseMonitor, AnotherHolderOfTheLockMakesItBusyAtOnce)
{
    int const holder = ::open(lock.path().c_str(), O_RDWR | O_CLOEXEC);
    struct flock whole{};
    whole.l_type = F_WRLCK;
    whole.l_whence = SEEK_SET;
    ASSERT_EQ(::fcntl(holder, F_OFD_SETLK, &whole), 0);
    auto const before = steady_clock::now();
    EXPECT_EQ(error_of(monitor.send({opcode::GVD, 0, 0, 0, 0})), Errc::busy);
    EXPECT_LT(steady_clock::now() - before, 100ms);
    EXPECT_TRUE(device.held.empty());
    ::close(holder);
}

TEST_F(RealSenseMonitor, BadRepliesFail)
{
    device.answer(0xFFFFFFFE, {}, 0);
    EXPECT_EQ(error_of(monitor.send({opcode::GVD, 0, 0, 0, 0})), Errc::device_error);
    device.answer(opcode::GVD, {}, 1017);
    EXPECT_EQ(error_of(monitor.send({opcode::GVD, 0, 0, 0, 0})), Errc::protocol_error);
    device.answer(opcode::GVD, {}, 1016);
    EXPECT_TRUE(monitor.send({opcode::GVD, 0, 0, 0, 0}));
}

TEST_F(RealSenseMonitor, FailsOnABadDescriptor)
{
    Monitor closed{device.query(), -1};
    EXPECT_EQ(error_of(closed.send({opcode::GVD, 0, 0, 0, 0})), std::errc::bad_file_descriptor);
    EXPECT_TRUE(device.sent.empty());
}

TEST_F(RealSenseMonitorDeathTest, CommandsOffTheListAbort)
{
    EXPECT_DEATH(static_cast<void>(monitor.send({opcode::GVD, 1, 0, 0, 0})), "");
    EXPECT_DEATH(static_cast<void>(monitor.send({opcode::GETINTCAL, 31, 0, 0, 0})), "");
    EXPECT_DEATH(static_cast<void>(monitor.send({opcode::GETINTCAL, COEFFICIENTS_TABLE, 1, 0, 0})), "");
    EXPECT_DEATH(static_cast<void>(monitor.send({opcode::GET_ADV, DEPTH_TABLE, 1, 0, 0})), "");
    EXPECT_DEATH(static_cast<void>(monitor.send({opcode::UAMG, 0, 0, 0, 1})), "");
    for (uint32_t const writer : {0x0Au, 0x16u, 0x1Eu, 0x20u, 0x2Du, 0x69u})
    {
        EXPECT_DEATH(static_cast<void>(monitor.send({writer, 0, 0, 0, 0})), "") << writer;
    }
}
