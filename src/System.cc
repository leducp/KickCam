#include <fcntl.h>

#include <cerrno>

#include "System.h"

namespace kickcam
{
    std::unexpected<std::error_code> last_error()
    {
        return std::unexpected(std::error_code{errno, std::system_category()});
    }

    steady_clock::time_point later(steady_clock::time_point from, nanoseconds delay)
    {
        if (delay > steady_clock::time_point::max() - from)
        {
            return steady_clock::time_point::max();
        }
        return from + delay;
    }

    timespec timespec_of(nanoseconds duration)
    {
        timespec time{};
        time.tv_sec = static_cast<time_t>(duration.count() / 1'000'000'000);
        time.tv_nsec = static_cast<long>(duration.count() % 1'000'000'000);
        return time;
    }

    result<int> open_node(std::string const& path, int flags)
    {
        int const fd = ::open(path.c_str(), flags);
        if (fd >= 0)
        {
            return fd;
        }
        if (errno == EACCES or errno == EPERM or errno == EBUSY)
        {
            return make_unexpected(Errc::access_denied);
        }
        if (errno == ENOENT or errno == ENODEV or errno == ENXIO)
        {
            return make_unexpected(Errc::device_lost);
        }
        return last_error();
    }
}
