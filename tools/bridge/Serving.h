#ifndef KICKCAM_TOOLS_BRIDGE_SERVING_H
#define KICKCAM_TOOLS_BRIDGE_SERVING_H

#include <sys/types.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <system_error>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/gev/Address.h"

namespace kickcam::bridge
{
    constexpr std::size_t MAX_CAMERAS = 10;
    constexpr std::size_t MAX_BUFFERS = 32;
    constexpr std::size_t MAX_IDENTITY = 16;
    constexpr int MIN_PACKET_SIZE = 576;

    struct Setting
    {
        std::string feature;
        std::string value;
    };

    struct CameraConfig
    {
        std::string id;
        gev::Ipv4 address;
        std::string name;
        std::string serial;
        std::vector<Setting> settings;
    };

    struct Config
    {
        int max_packet_size{65535};
        int buffers{4};
        int resend_frames{2};
        int priority{-1};
        int dscp{0};
        int pace_rate{-1}; // Mbit/s; -1 for half the link speed
        bool stats{false};
        std::vector<CameraConfig> cameras;
    };

    result<Config, std::string> parse(std::span<char* const> arguments);

    // A replug makes a new node, even one with the same device number.
    struct Node
    {
        dev_t number;
        dev_t filesystem;
        ino_t inode;

        bool operator==(Node const&) const = default;
    };

    result<Node, std::string> node_at(std::string const& path);

    // An error a retry can clear: the device busy, silent, gone or failing I/O. Anything else is a configuration error.
    bool transient(std::error_code code);

    struct Pacing
    {
        uint64_t frames{0};
        uint64_t overruns{0};
        int streak{0};
        bool warned{false};
    };

    // Called once a second with the bridge's counters. True once, when most frames overran for SUSTAINED_OVERRUNS
    // intervals in a row: a single late iteration overruns a few frames at any rate.
    constexpr int SUSTAINED_OVERRUNS = 3;
    bool pace_too_low(Pacing& pacing, uint64_t frames, uint64_t overruns);
}

#endif
