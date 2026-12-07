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

    // The frame a block's leader and trailer describe, buffer and host_timestamp aside. valid: the payload bytes
    // received up to and including the first short transfer, that the buffer holds. A block KickCam cannot place, or of
    // a payload type other than image, is aborted with size 0. Fails with Errc::protocol_error when the stream is out of
    // step: a leader or trailer without its magic, or the trailer of another block.
    result<Frame> check_block(std::span<uint8_t const> leader, std::span<uint8_t const> trailer, std::size_t valid);
}

#endif
