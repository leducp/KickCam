#include <gtest/gtest.h>

#include <array>
#include <thread>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "gev/Socket.h"
#include "StoppableThread.h"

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

    // 2^32 + 10 ms, of which a 32-bit poll timeout would keep 10 ms.
    auto received = receiver->receive(buffer, steady_clock::now() + milliseconds{(int64_t{1} << 32) + 10});
    ASSERT_TRUE(received) << received.error().message();
    EXPECT_EQ(received->size, 4u);

    received = receiver->receive(buffer, steady_clock::time_point::max());
    ASSERT_TRUE(received) << received.error().message();
    EXPECT_EQ(received->size, 4u);
}
