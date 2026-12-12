#ifndef KICKCAM_TOOLS_UI_LOG_H
#define KICKCAM_TOOLS_UI_LOG_H

#include <chrono>
#include <cstddef>
#include <deque>
#include <string>

namespace kickcam::ui
{
    enum class Level
    {
        info,
        warning,
        error,
    };

    // Keeps the latest LINES lines. A line repeating the last one's level and text counts as a repeat of it.
    class Log
    {
    public:
        static constexpr std::size_t LINES = 500;

        struct Line
        {
            std::chrono::system_clock::time_point time;
            Level level;
            std::string text;
            int repeats;
        };

        void add(Level level, std::string text);
        void info(std::string text);
        void warning(std::string text);
        void error(std::string text);

        // Oldest first.
        std::deque<Line> const& lines() const;
        void clear();

    private:
        std::deque<Line> lines_;
    };

    // HH:MM:SS in local time.
    std::string clock_time(std::chrono::system_clock::time_point time);
}

#endif
