#include <gtest/gtest.h>

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <string>

#include "common/helpers.h"
#include "gev/ServingChecks.h"

using namespace kickcam;
using namespace kickcam::gev;

TEST(ServingNode, ChangesWhenThePathIsRecreated)
{
    TemporaryFile file;
    auto const before = node_at(file.path());
    ASSERT_TRUE(before) << before.error();
    EXPECT_EQ(node_at(file.path()), before);

    ASSERT_EQ(::unlink(file.path().c_str()), 0);
    EXPECT_FALSE(node_at(file.path()));
    int const fd = ::open(file.path().c_str(), O_CREAT | O_WRONLY | O_CLOEXEC, 0600);
    ASSERT_GE(fd, 0);
    ::close(fd);
    auto const after = node_at(file.path());
    ASSERT_TRUE(after) << after.error();
    EXPECT_EQ(after->number, before->number);
    EXPECT_NE(after, before);
}

TEST(ServingNode, IsThePathInASpec)
{
    EXPECT_EQ(node_path("/dev/video0"), "/dev/video0");
    EXPECT_EQ(node_path("uvc:/dev/v4l/by-path/pci-0000:00:14.0-usb-0:1:1.0-video-index0"),
              "/dev/v4l/by-path/pci-0000:00:14.0-usb-0:1:1.0-video-index0");
    EXPECT_EQ(node_path("/dev/v4l/by-path/pci-0000:00:14.0"), "/dev/v4l/by-path/pci-0000:00:14.0");
    EXPECT_EQ(node_path("playerone:4-1"), "");
    EXPECT_EQ(node_path("gev:192.168.1.10"), "");
    EXPECT_EQ(node_path("left"), "");
}

TEST(ServingTransient, RetriesOnlyTransportErrors)
{
    EXPECT_TRUE(transient(make_error_code(Errc::busy)));
    EXPECT_TRUE(transient(make_error_code(Errc::timeout)));
    EXPECT_TRUE(transient(make_error_code(Errc::device_lost)));
    EXPECT_TRUE(transient(std::error_code{EIO, std::system_category()}));
    EXPECT_FALSE(transient(make_error_code(Errc::invalid_value)));
    EXPECT_FALSE(transient(make_error_code(Errc::out_of_range)));
    EXPECT_FALSE(transient(make_error_code(Errc::not_available)));
    EXPECT_FALSE(transient(make_error_code(Errc::not_writable)));
}

TEST(ServingPacing, IgnoresALateIteration)
{
    Pacing pacing;
    EXPECT_FALSE(pace_too_low(pacing, 30, 2));
    EXPECT_FALSE(pace_too_low(pacing, 60, 2));
    EXPECT_FALSE(pace_too_low(pacing, 90, 30));
    EXPECT_FALSE(pace_too_low(pacing, 120, 58));
    EXPECT_FALSE(pace_too_low(pacing, 150, 60));
    EXPECT_FALSE(pace_too_low(pacing, 180, 90));
}

TEST(ServingPacing, WarnsOnceWhenMostFramesOverrun)
{
    Pacing pacing;
    for (int second = 1; second < SUSTAINED_OVERRUNS; ++second)
    {
        EXPECT_FALSE(pace_too_low(pacing, second * 30, second * 29));
    }
    EXPECT_TRUE(pace_too_low(pacing, SUSTAINED_OVERRUNS * 30, SUSTAINED_OVERRUNS * 29));
    EXPECT_FALSE(pace_too_low(pacing, (SUSTAINED_OVERRUNS + 1) * 30, (SUSTAINED_OVERRUNS + 1) * 29));
}
