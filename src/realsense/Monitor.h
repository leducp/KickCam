#ifndef KICKCAM_REALSENSE_MONITOR_H
#define KICKCAM_REALSENSE_MONITOR_H

#include <array>
#include <cstdint>
#include <vector>

#include "kickcam/Error.h"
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

    // Calibration tables and advanced-mode tables.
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

    // The only commands the hardware monitor is sent: reads that change nothing on the device.
    constexpr std::array<Command, 5> MONITOR_COMMANDS
    {{
        {opcode::GVD, 0, 0, 0, 0},
        {opcode::GETINTCAL, COEFFICIENTS_TABLE, 0, 0, 0},
        {opcode::GETINTCAL, COLOR_TABLE, 0, 0, 0},
        {opcode::UAMG, 0, 0, 0, 0},
        {opcode::GET_ADV, DEPTH_TABLE, 0, 0, 0},
    }};

    // The hardware monitor: commands written to the depth unit's selector 1, the reply read back from it. A command
    // off MONITOR_COMMANDS aborts, in release builds too: the others write the flash, the calibration or the presets.
    class Monitor
    {
    public:
        // query reaches the depth unit through fd, an open descriptor of the device's first capture node. librealsense
        // holds the OFD write lock on that node around its own transactions, and every send takes it on fd.
        Monitor(Query query, int fd);

        // The reply's data. Fails with Errc::busy when another process holds the lock for 5 s, Errc::device_error when the
        // device answers with a status instead of the opcode, Errc::protocol_error when the reply's size does not fit.
        result<std::vector<uint8_t>> send(Command const& command);

    private:
        Query query_;
        int fd_;
    };
}

#endif
