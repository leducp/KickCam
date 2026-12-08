#include <gtest/gtest.h>

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <string>
#include <vector>

#include "Serving.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::bridge;

namespace
{
    result<Config, std::string> parse_line(std::vector<std::string> words)
    {
        std::vector<char*> arguments;
        for (std::string& word : words)
        {
            arguments.push_back(word.data());
        }
        return parse(arguments);
    }
}

TEST(BridgeParse, TakesGlobalOptionsThenCameraGroups)
{
    auto config = parse_line({"--buffers", "3", "--stats", "--camera", "/dev/video0", "--address", "127.0.0.1", "--name", "left",
                              "--set", "Width=640", "--camera", "/dev/v4l/by-id/right", "--address", "127.0.0.2", "--name", "right",
                              "--serial", "R1"});
    ASSERT_TRUE(config) << config.error();
    EXPECT_EQ(config->buffers, 3);
    EXPECT_TRUE(config->stats);
    ASSERT_EQ(config->cameras.size(), 2);
    EXPECT_EQ(config->cameras[0].id, "/dev/video0");
    EXPECT_EQ(config->cameras[0].serial, "left");
    ASSERT_EQ(config->cameras[0].settings.size(), 1);
    EXPECT_EQ(config->cameras[0].settings[0].feature, "Width");
    EXPECT_EQ(config->cameras[0].settings[0].value, "640");
    EXPECT_EQ(config->cameras[1].serial, "R1");
}

TEST(BridgeParse, RejectsAnInvalidLine)
{
    auto const port = parse_line({"--camera", "4-1", "--address", "127.0.0.1", "--name", "a"});
    ASSERT_FALSE(port);
    EXPECT_EQ(port.error(), "--camera 4-1: expected a device path");
    EXPECT_FALSE(parse_line({"--camera", "/dev/video0", "--address", "127.0.0.1", "--name", "a", "--buffers", "3"}));
    EXPECT_FALSE(parse_line({"--camera", "/dev/video0", "--name", "a"}));
    EXPECT_FALSE(parse_line({"--buffers", "0", "--resend-frames", "0", "--camera", "/dev/video0", "--address", "127.0.0.1",
                             "--name", "a"}));
    EXPECT_FALSE(parse_line({"--buffers", "0", "--resend-frames", "4", "--camera", "/dev/video0", "--address", "127.0.0.1",
                             "--name", "a"}));
    EXPECT_FALSE(parse_line({"--buffers", "30", "--resend-frames", "2", "--camera", "/dev/video0", "--address", "127.0.0.1",
                             "--name", "a"}));
    EXPECT_TRUE(parse_line({"--buffers", "29", "--resend-frames", "2", "--camera", "/dev/video0", "--address", "127.0.0.1",
                            "--name", "a"}));
    EXPECT_FALSE(parse_line({"--camera", "/dev/video0", "--address", "127.0.0.1", "--name", "a", "--camera", "/dev/video2",
                             "--address", "127.0.0.1", "--name", "b"}));
    EXPECT_FALSE(parse_line({"--camera", "/dev/video0", "--address", "127.0.0.1", "--name", "a", "--set", "=1"}));
}

TEST(BridgeNode, ChangesWhenThePathIsRecreated)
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

TEST(BridgeTransient, RetriesOnlyTransportErrors)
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

TEST(BridgePacing, IgnoresALateIteration)
{
    Pacing pacing;
    EXPECT_FALSE(pace_too_low(pacing, 30, 2));
    EXPECT_FALSE(pace_too_low(pacing, 60, 2));
    EXPECT_FALSE(pace_too_low(pacing, 90, 30));
    EXPECT_FALSE(pace_too_low(pacing, 120, 58));
    EXPECT_FALSE(pace_too_low(pacing, 150, 60));
    EXPECT_FALSE(pace_too_low(pacing, 180, 90));
}

TEST(BridgePacing, WarnsOnceWhenMostFramesOverrun)
{
    Pacing pacing;
    for (int second = 1; second < SUSTAINED_OVERRUNS; ++second)
    {
        EXPECT_FALSE(pace_too_low(pacing, second * 30, second * 29));
    }
    EXPECT_TRUE(pace_too_low(pacing, SUSTAINED_OVERRUNS * 30, SUSTAINED_OVERRUNS * 29));
    EXPECT_FALSE(pace_too_low(pacing, (SUSTAINED_OVERRUNS + 1) * 30, (SUSTAINED_OVERRUNS + 1) * 29));
}
