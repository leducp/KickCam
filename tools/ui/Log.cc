#include "Log.h"

#include <ctime>
#include <format>
#include <utility>

namespace kickcam::ui
{
    void Log::add(Level level, std::string text)
    {
        auto const now = std::chrono::system_clock::now();
        if (level == Level::error)
        {
            ++errors_;
        }
        if (not lines_.empty() and lines_.back().level == level and lines_.back().text == text)
        {
            ++lines_.back().repeats;
            lines_.back().time = now;
            return;
        }
        lines_.push_back({now, level, std::move(text), 0});
        if (lines_.size() > LINES)
        {
            lines_.pop_front();
        }
    }

    void Log::info(std::string text)
    {
        add(Level::info, std::move(text));
    }

    void Log::warning(std::string text)
    {
        add(Level::warning, std::move(text));
    }

    void Log::error(std::string text)
    {
        add(Level::error, std::move(text));
    }

    std::size_t Log::errors() const
    {
        return errors_;
    }

    std::deque<Log::Line> const& Log::lines() const
    {
        return lines_;
    }

    void Log::clear()
    {
        lines_.clear();
    }

    std::string clock_time(std::chrono::system_clock::time_point time)
    {
        std::time_t const seconds = std::chrono::system_clock::to_time_t(time);
        std::tm local{};
        localtime_r(&seconds, &local);
        return std::format("{:02}:{:02}:{:02}", local.tm_hour, local.tm_min, local.tm_sec);
    }
}
