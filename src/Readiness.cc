#include <algorithm>
#include <array>
#include <cassert>
#include <cerrno>
#include <climits>

#include "System.h"
#include "kickcam/Readiness.h"
#include "kickcam/Stream.h"

namespace kickcam
{
    namespace
    {
        int poll_until(std::span<pollfd> fds, steady_clock::time_point until)
        {
            auto const now = steady_clock::now();
            nanoseconds left{0};
            if (until > now)
            {
                left = until - now;
            }
#if defined(__linux__)
            if (until == steady_clock::time_point::max())
            {
                return ::ppoll(fds.data(), fds.size(), nullptr, nullptr);
            }
            timespec const limit = timespec_of(left);
            return ::ppoll(fds.data(), fds.size(), &limit, nullptr);
#else
            int timeout = -1;
            if (until != steady_clock::time_point::max())
            {
                timeout = static_cast<int>(std::min<int64_t>(ceil<milliseconds>(left).count(), INT_MAX));
            }
            return ::poll(fds.data(), static_cast<nfds_t>(fds.size()), timeout);
#endif
        }
    }

    Readiness readiness(Stream const& stream)
    {
        return stream.current_readiness();
    }

    void combine(Readiness& combined, Readiness const& part, std::span<pollfd> storage)
    {
        std::size_t const count = combined.fds.size();
        assert(count + part.fds.size() <= storage.size());
        std::ranges::copy(part.fds, storage.begin() + static_cast<std::ptrdiff_t>(count));
        combined.fds = storage.first(count + part.fds.size());
        combined.due = std::min(combined.due, part.due);
    }

    result<void> wait_any(std::span<Readiness const> set, std::span<bool> ready, steady_clock::time_point deadline)
    {
        assert(ready.size() == set.size());
        std::array<pollfd, WAIT_ANY_FDS> fds;
        std::array<std::size_t, WAIT_ANY_FDS> owners;
        std::size_t count = 0;
        steady_clock::time_point until = deadline;
        for (std::size_t i = 0; i < set.size(); ++i)
        {
            until = std::min(until, set[i].due);
            for (pollfd const& fd : set[i].fds)
            {
                if (fd.fd < 0)
                {
                    continue;
                }
                assert(count < WAIT_ANY_FDS);
                fds[count] = {fd.fd, fd.events, 0};
                owners[count] = i;
                ++count;
            }
        }

        std::ranges::fill(ready, false);
        if (poll_until(std::span{fds}.first(count), until) < 0 and errno != EINTR)
        {
            return last_error();
        }
        for (std::size_t k = 0; k < count; ++k)
        {
            if (fds[k].revents != 0)
            {
                ready[owners[k]] = true;
            }
        }
        auto const now = steady_clock::now();
        for (std::size_t i = 0; i < set.size(); ++i)
        {
            if (set[i].due <= now)
            {
                ready[i] = true;
            }
        }
        return {};
    }
}
