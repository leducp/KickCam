#include <gtest/gtest.h>

#include <array>
#include <thread>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "gev/Socket.h"
#include "StoppableThread.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::gev;

TEST(Socket, WaitsUntilADeadlineBeyondThePollRange)
{
    auto receiver = Socket::open(0);
    auto sender = Socket::open(0);
    ASSERT_TRUE(receiver);
    ASSERT_TRUE(sender);
    Endpoint const to{{{127, 0, 0, 1}}, receiver->port(), 0};
    auto send_twice = [&]
    {
        std::array<uint8_t, 4> const datagram{1, 2, 3, 4};
        std::this_thread::sleep_for(100ms);
        EXPECT_TRUE(sender->send(to, datagram));
        std::this_thread::sleep_for(100ms);
        EXPECT_TRUE(sender->send(to, datagram));
    };
    StoppableThread sending{send_twice};
    std::array<uint8_t, 16> buffer{};

    // A 32-bit timeout would wrap to 10 ms.
    auto received = receiver->receive(buffer, steady_clock::now() + milliseconds{(int64_t{1} << 32) + 10});
    ASSERT_TRUE(received) << received.error().message();
    EXPECT_EQ(received->size, 4u);

    received = receiver->receive(buffer, steady_clock::time_point::max());
    ASSERT_TRUE(received) << received.error().message();
    EXPECT_EQ(received->size, 4u);
}

TEST(Socket, TheEarliestDeadlineDoesNotWait)
{
    auto receiver = Socket::open(0);
    auto sender = Socket::open(0);
    ASSERT_TRUE(receiver);
    ASSERT_TRUE(sender);
    // Ends the wait if the deadline is taken for a distant one.
    auto send_late = [&]
    {
        std::array<uint8_t, 4> const datagram{1, 2, 3, 4};
        std::this_thread::sleep_for(500ms);
        EXPECT_TRUE(sender->send({{{127, 0, 0, 1}}, receiver->port(), 0}, datagram));
    };
    StoppableThread late{send_late};
    std::array<uint8_t, 16> buffer{};
    auto const before = steady_clock::now();
    EXPECT_EQ(error_of(receiver->receive(buffer, steady_clock::time_point::min())), Errc::timeout);
    EXPECT_LT(steady_clock::now() - before, 400ms);
}
