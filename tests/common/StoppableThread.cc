#include "StoppableThread.h"

namespace kickcam
{
    StoppableThread::Token::Token(std::atomic<bool> const& stopping)
        : stopping_{stopping}
    {
    }

    bool StoppableThread::Token::stop_requested() const
    {
        return stopping_.load();
    }

    StoppableThread::~StoppableThread()
    {
        request_stop();
        join();
    }

    void StoppableThread::request_stop()
    {
        stopping_ = true;
    }

    void StoppableThread::join()
    {
        if (thread_.joinable())
        {
            thread_.join();
        }
    }
}
