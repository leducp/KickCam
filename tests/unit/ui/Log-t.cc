#include <gtest/gtest.h>

#include <format>

#include "Log.h"

using namespace kickcam::ui;

TEST(Log, a_repeated_line_counts_instead_of_adding)
{
    Log log;
    log.error("stream: timeout");
    log.error("stream: timeout");
    log.info("stream: timeout");
    ASSERT_EQ(log.lines().size(), 2u);
    EXPECT_EQ(log.lines()[0].repeats, 1);
    EXPECT_EQ(log.lines()[0].level, Level::error);
    EXPECT_EQ(log.lines()[1].level, Level::info);
    log.clear();
    EXPECT_TRUE(log.lines().empty());
}

TEST(Log, keeps_the_latest_lines)
{
    Log log;
    for (std::size_t i = 0; i < Log::LINES + 5; ++i)
    {
        log.info(std::format("line {}", i));
    }
    ASSERT_EQ(log.lines().size(), Log::LINES);
    EXPECT_EQ(log.lines().front().text, "line 5");
}

TEST(Log, clock_time_is_hours_minutes_seconds)
{
    std::string const text = clock_time(std::chrono::system_clock::now());
    ASSERT_EQ(text.size(), 8u);
    EXPECT_EQ(text[2], ':');
    EXPECT_EQ(text[5], ':');
}

TEST(Log, counts_every_error)
{
    Log log;
    log.error("a");
    log.error("a");
    log.warning("b");
    log.clear();
    log.error("c");
    EXPECT_EQ(log.errors(), 3u);
}
