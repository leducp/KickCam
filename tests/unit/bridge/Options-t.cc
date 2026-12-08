#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "Options.h"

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
    auto config = parse_line({"--buffers", "3", "--stats", "--verbose", "--pace-rate", "800", "--camera", "/dev/video0", "--address",
                              "127.0.0.1", "--name", "left", "--set", "Width=640", "--camera", "uvc:/dev/v4l/by-id/right", "--address",
                              "127.0.0.2", "--name", "right", "--serial", "R1"});
    ASSERT_TRUE(config) << config.error();
    EXPECT_EQ(config->options.bridge.queued, 3u);
    EXPECT_EQ(config->options.pace_rate, 100'000'000);
    EXPECT_TRUE(config->stats);
    EXPECT_TRUE(config->verbose);
    ASSERT_EQ(config->sources.size(), 2);
    EXPECT_EQ(config->sources[0].spec, "/dev/video0");
    EXPECT_EQ(config->sources[0].address, (gev::Ipv4{{127, 0, 0, 1}}));
    ASSERT_EQ(config->sources[0].settings.size(), 1);
    EXPECT_EQ(config->sources[0].settings[0].feature, "Width");
    EXPECT_EQ(config->sources[0].settings[0].value, "640");
    EXPECT_EQ(config->sources[1].spec, "uvc:/dev/v4l/by-id/right");
    EXPECT_EQ(config->sources[1].serial, "R1");
}

TEST(BridgeParse, RejectsAnInvalidLine)
{
    auto const port = parse_line({"--camera", "4-1", "--address", "127.0.0.1", "--name", "a"});
    ASSERT_FALSE(port);
    EXPECT_EQ(port.error(), "--camera 4-1: expected a device path or <transport>:<camera>");
    EXPECT_FALSE(parse_line({"--camera", "/dev/video0", "--address", "127.0.0.1", "--name", "a", "--buffers", "3"}));
    EXPECT_FALSE(parse_line({"--buffers", "33", "--camera", "/dev/video0", "--address", "127.0.0.1", "--name", "a"}));
    EXPECT_FALSE(parse_line({"--camera", "/dev/video0", "--address", "localhost", "--name", "a"}));
    EXPECT_FALSE(parse_line({"--camera", "/dev/video0", "--address", "127.0.0.1", "--name", "a", "--set", "=1"}));
    EXPECT_FALSE(parse_line({"--camera", "/dev/video0", "--name"}));
    EXPECT_FALSE(parse_line({"--name", "a"}));
    EXPECT_FALSE(parse_line({"--stats"}));
}
