#ifndef KICKCAM_U3V_BLOCK_H
#define KICKCAM_U3V_BLOCK_H

#include <cstddef>
#include <cstdint>
#include <span>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"

namespace kickcam::u3v
{
    constexpr uint32_t LEADER_MAGIC = 0x4C563355;
    constexpr uint32_t TRAILER_MAGIC = 0x54563355;

    // valid counts buffered payload bytes through the first short transfer. Unsupported or misplaced blocks return an
    // aborted frame of size 0. Returns Errc::protocol_error for bad leader or trailer magic or mismatched block IDs.
    // The caller supplies buffer and host_timestamp.
    result<Frame> check_block(std::span<uint8_t const> leader, std::span<uint8_t const> trailer, std::size_t valid);
}

#endif
