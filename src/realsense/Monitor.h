#ifndef KICKCAM_REALSENSE_MONITOR_H
#define KICKCAM_REALSENSE_MONITOR_H

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "realsense/Xu.h"

namespace kickcam::realsense
{
    namespace opcode
    {
        constexpr uint32_t GVD = 0x10;       // firmware version and capabilities
        constexpr uint32_t GETINTCAL = 0x15; // a calibration table
        constexpr uint32_t GET_ADV = 0x2C;   // an advanced-mode table
        constexpr uint32_t UAMG = 0x30;      // whether advanced mode is on
    }

    constexpr uint32_t COEFFICIENTS_TABLE = 25;
    constexpr uint32_t COLOR_TABLE = 32;
    constexpr uint32_t DEPTH_TABLE = 9;

    struct Command
    {
        uint32_t opcode;
        uint32_t p1;
        uint32_t p2;
        uint32_t p3;
        uint32_t p4;

        bool operator==(Command const&) const = default;
    };

    constexpr std::array<Command, 5> MONITOR_COMMANDS
    {{
        {opcode::GVD, 0, 0, 0, 0},
        {opcode::GETINTCAL, COEFFICIENTS_TABLE, 0, 0, 0},
        {opcode::GETINTCAL, COLOR_TABLE, 0, 0, 0},
        {opcode::UAMG, 0, 0, 0, 0},
        {opcode::GET_ADV, DEPTH_TABLE, 0, 0, 0},
    }};

    // D455 monitor replies use the same depth selector (1) as commands. Unlisted commands abort in every build because
    // they can write flash, calibration or presets.
    class Monitor
    {
    public:
        // Use the first capture node for fd. Every send takes the same open-file-description write lock as
        // librealsense.
        Monitor(Query query, int fd);

        // A D455 status in place of the opcode gives Errc::device_error. A bad reply size gives Errc::protocol_error.
        // Errc::busy means the lock or reply is pending. Repeat the same command from ready_at() to resume. A different
        // command replaces it.
        result<std::vector<uint8_t>> send(Command const& command);

        steady_clock::time_point ready_at() const;

        void cancel();

    private:
        void unlock();

        Query query_;
        int fd_;
        std::optional<Command> pending_;
        steady_clock::time_point ready_at_{steady_clock::time_point::min()};
    };
}

#endif
