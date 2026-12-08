#ifndef KICKCAM_TESTS_COMMON_STOPPABLE_THREAD_H
#define KICKCAM_TESTS_COMMON_STOPPABLE_THREAD_H

#include <atomic>
#include <thread>
#include <type_traits>
#include <utility>

namespace kickcam
{
    // Xcode 16 libc++ requires -fexperimental-library for std::jthread. Destruction requests a stop and joins the
    // thread.
    class StoppableThread
    {
    public:
        class Token
        {
        public:
            Token(std::atomic<bool> const& stopping);
            bool stop_requested() const;

        private:
            std::atomic<bool> const& stopping_;
        };

        template<typename Function>
        StoppableThread(Function function)
            : thread_{[token = Token{stopping_}, function = std::move(function)]() mutable { run(function, token); }}
        {
        }

        ~StoppableThread();

        StoppableThread(StoppableThread const&) = delete;
        StoppableThread& operator=(StoppableThread const&) = delete;

        void request_stop();
        void join();

    private:
        template<typename Function>
        static void run(Function& function, [[maybe_unused]] Token const& token)
        {
            if constexpr (std::is_invocable_v<Function&, Token>)
            {
                function(token);
            }
            else
            {
                function();
            }
        }

        std::atomic<bool> stopping_{false}; // declared first: the thread reads it from its first instruction
        std::thread thread_;
    };
}

#endif
