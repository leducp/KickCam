#include <gtest/gtest.h>

#include <fcntl.h>
#include <unistd.h>

#include "realsense/Monitor.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::realsense;

// Waits for the 5 s the monitor gives another holder of the lock.
TEST(RealSenseMonitor, GivesUpWhenAnotherHoldsTheLock)
{
    TemporaryFile lock;
    int const holder = ::open(lock.path().c_str(), O_RDWR | O_CLOEXEC);
    struct flock whole{};
    whole.l_type = F_WRLCK;
    whole.l_whence = SEEK_SET;
    ASSERT_EQ(::fcntl(holder, F_OFD_SETLK, &whole), 0);
    int sent = 0;
    Query const device = [&](uint8_t, uint8_t, uint8_t, std::span<uint8_t>) -> result<void>
    {
        ++sent;
        return {};
    };
    Monitor monitor{device, lock.fd()};
    EXPECT_EQ(error_of(monitor.send({opcode::GVD, 0, 0, 0, 0})), Errc::busy);
    EXPECT_EQ(sent, 0);
    ::close(holder);
}
