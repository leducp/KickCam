#ifndef KICKCAM_TOOLS_VIEWER_LOG_H
#define KICKCAM_TOOLS_VIEWER_LOG_H

#include <deque>
#include <string>

#include "kickcam/duration.h"

namespace kickcam::viewer
{
    // Keeps the latest lines only. A line with the same key and level as the last one replaces it and counts the
    // repeat; the key defaults to the text.
    class Log
    {
    public:
        void info(std::string text, std::string key = {});
        void error(std::string text, std::string key = {});

        // Empty until an error, and after Clear.
        std::string const& latest_error() const;

        // A Clear button over the lines, scrolled to the end unless the user scrolled up.
        void draw();

    private:
        struct Line
        {
            steady_clock::time_point time;
            std::string text;
            std::string key;
            bool error;
            int repeats;
        };

        void add(std::string text, std::string key, bool error);

        steady_clock::time_point start_{steady_clock::now()};
        std::deque<Line> lines_;
        std::string latest_error_;
    };
}

#endif
