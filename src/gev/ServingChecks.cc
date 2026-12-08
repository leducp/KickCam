#include <sys/stat.h>

#include <cerrno>
#include <cstring>
#include <format>

#include "gev/ServingChecks.h"

namespace kickcam::gev
{
    result<Node, std::string> node_at(std::string const& path)
    {
        struct stat status{};
        if (::stat(path.c_str(), &status) < 0)
        {
            return std::unexpected(std::format("{}: {}", path, std::strerror(errno)));
        }
        return Node{status.st_rdev, status.st_dev, status.st_ino};
    }

    std::string_view node_path(std::string_view spec)
    {
        if (not spec.starts_with('/'))
        {
            std::size_t const colon = spec.find(':');
            if (colon == std::string_view::npos)
            {
                return {};
            }
            spec.remove_prefix(colon + 1);
        }
        if (not spec.starts_with('/'))
        {
            return {};
        }
        return spec;
    }

    bool transient(std::error_code code)
    {
        if (code.category() != error_category())
        {
            return true;
        }
        return code == Errc::busy or code == Errc::timeout or code == Errc::device_lost or code == Errc::protocol_error;
    }

    bool pace_too_low(Pacing& pacing, uint64_t frames, uint64_t overruns)
    {
        uint64_t const sent = frames - pacing.frames;
        uint64_t const overran = overruns - pacing.overruns;
        pacing.frames = frames;
        pacing.overruns = overruns;
        if (sent > 0 and overran * 2 > sent)
        {
            ++pacing.streak;
        }
        else
        {
            pacing.streak = 0;
        }
        if (pacing.warned or pacing.streak < SUSTAINED_OVERRUNS)
        {
            return false;
        }
        pacing.warned = true;
        return true;
    }
}
