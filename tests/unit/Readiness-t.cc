#include <gtest/gtest.h>

#include <signal.h>
#include <sys/time.h>
#include <unistd.h>

#include <array>
#include <utility>
#include <vector>

#include "kickcam/Readiness.h"
#include "kickcam/Stream.h"

using namespace kickcam;

namespace
{
    struct Object
    {
        friend Readiness readiness(Object const& object)
        {
            return {object.fds, object.due};
        }

        std::vector<pollfd> fds;
        steady_clock::time_point due{steady_clock::time_point::max()};
    };

    static_assert(Waitable<Object>);
    static_assert(Waitable<Stream>);

    // Both ends close on destruction.
    struct Pipe
    {
        Pipe()
        {
            EXPECT_EQ(::pipe(ends.data()), 0);
        }

        ~Pipe()
        {
            ::close(ends[0]);
            ::close(ends[1]);
        }

        pollfd reader() const
        {
            return {ends[0], POLLIN, 0};
        }

        void write()
        {
            uint8_t const byte = 0;
            EXPECT_EQ(::write(ends[1], &byte, 1), 1);
        }

        std::array<int, 2> ends{-1, -1};
    };

    void on_alarm(int)
    {
    }

    class WaitAny : public testing::Test
    {
    protected:
        result<void> wait(nanoseconds timeout)
        {
            std::array const set{readiness(objects[0]), readiness(objects[1])};
            return wait_any(set, ready, steady_clock::now() + timeout);
        }

        std::array<Object, 2> objects;
        std::array<bool, 2> ready{true, true}; // left from an earlier wait
    };
}

TEST_F(WaitAny, MarksTheOwnerOfAReadyDescriptor)
{
    Pipe first;
    Pipe second;
    Pipe third;
    objects[0].fds = {first.reader(), {-1, POLLIN, 0}, second.reader()};
    objects[1].fds = {third.reader()};
    second.write();
    ASSERT_TRUE(wait(5s));
    EXPECT_EQ(ready, (std::array{true, false}));
}

// Linux reports POLLHUP alone on a pipe without writers, macOS with POLLIN.
TEST_F(WaitAny, MarksAHangup)
{
    Pipe pipe;
    objects[1].fds = {pipe.reader()};
    ::close(std::exchange(pipe.ends[1], -1));
    ASSERT_TRUE(wait(5s));
    EXPECT_EQ(ready, (std::array{false, true}));
}

TEST_F(WaitAny, ReturnsAtOnceForAPastDueTime)
{
    Pipe pipe;
    objects[0].due = steady_clock::now() - 1ms;
    objects[0].fds = {pipe.reader()};
    pipe.write();
    objects[1].due = steady_clock::time_point::min();
    auto const start = steady_clock::now();
    ASSERT_TRUE(wait(5s));
    EXPECT_LT(steady_clock::now() - start, 1s);
    EXPECT_EQ(ready, (std::array{true, true}));
}

TEST_F(WaitAny, WakesAtTheEarliestDueTime)
{
    objects[0].due = steady_clock::now() + 5s;
    objects[1].due = steady_clock::now() + 20ms;
    auto const start = steady_clock::now();
    ASSERT_TRUE(wait(5s));
    EXPECT_GE(steady_clock::now() - start, 20ms);
    EXPECT_LT(steady_clock::now() - start, 1s);
    EXPECT_EQ(ready, (std::array{false, true}));
}

TEST_F(WaitAny, ClearsReadyAtTheDeadline)
{
    Pipe pipe;
    objects[0].fds = {pipe.reader()};
    auto const start = steady_clock::now();
    ASSERT_TRUE(wait(10ms));
    EXPECT_GE(steady_clock::now() - start, 10ms);
    EXPECT_EQ(ready, (std::array{false, false}));
}

TEST_F(WaitAny, ASignalEndsTheWait)
{
    struct sigaction action{};
    action.sa_handler = on_alarm;
    struct sigaction previous{};
    ASSERT_EQ(::sigaction(SIGALRM, &action, &previous), 0);
    itimerval timer{};
    timer.it_value.tv_usec = 20'000;
    ASSERT_EQ(::setitimer(ITIMER_REAL, &timer, nullptr), 0);
    auto const start = steady_clock::now();
    EXPECT_TRUE(wait(5s));
    EXPECT_LT(steady_clock::now() - start, 1s);
    EXPECT_EQ(ready, (std::array{false, false}));
    ::sigaction(SIGALRM, &previous, nullptr);
}

TEST_F(WaitAny, AnEmptySetWaitsForTheDeadline)
{
    auto const start = steady_clock::now();
    ASSERT_TRUE(wait_any({}, {}, start + 10ms));
    EXPECT_GE(steady_clock::now() - start, 10ms);
}

// Distinct pipes: macOS reports only one entry of a descriptor listed several times.
TEST_F(WaitAny, TakesAsManyDescriptorsAsItHolds)
{
    std::array<Pipe, WAIT_ANY_FDS> pipes;
    for (std::size_t i = 0; i < WAIT_ANY_FDS; ++i)
    {
        objects[i % 2].fds.push_back(pipes[i].reader());
    }
    pipes[0].write();
    pipes[WAIT_ANY_FDS - 1].write();
    ASSERT_TRUE(wait(5s));
    EXPECT_EQ(ready, (std::array{true, true}));
}
