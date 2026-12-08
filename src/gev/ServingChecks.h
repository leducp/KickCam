#ifndef KICKCAM_GEV_SERVING_CHECKS_H
#define KICKCAM_GEV_SERVING_CHECKS_H

#include <sys/types.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>

#include "kickcam/Error.h"

namespace kickcam::gev
{
    // A replug makes a new node, even one with the same device number.
    struct Node
    {
        dev_t number;
        dev_t filesystem;
        ino_t inode;

        bool operator==(Node const&) const = default;
    };

    result<Node, std::string> node_at(std::string const& path);

    // The device path in a spec, such as uvc:/dev/video0 or /dev/video0; empty when it names none.
    std::string_view node_path(std::string_view spec);

    // An error a retry can clear: the device busy, silent, gone or failing I/O. Anything else is a configuration error.
    bool transient(std::error_code code);

    struct Pacing
    {
        uint64_t frames{0};
        uint64_t overruns{0};
        int streak{0};
        bool warned{false};
    };

    // Called periodically with the bridge's counters. True once, when most frames overran for SUSTAINED_OVERRUNS
    // periods in a row: a single late iteration overruns a few frames at any rate.
    constexpr int SUSTAINED_OVERRUNS = 3;
    bool pace_too_low(Pacing& pacing, uint64_t frames, uint64_t overruns);
}

#endif
