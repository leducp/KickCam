#ifndef KICKCAM_PLAYERONE_FRAMING_H
#define KICKCAM_PLAYERONE_FRAMING_H

#include <cstddef>
#include <cstdint>
#include <span>

#include "kickcam/Error.h"

// Saturn-C SQR frames have a 12-byte header and a 4-byte trailer. Full 1024-byte packets have no terminating
// zero-length packet.
namespace kickcam::playerone
{
    constexpr std::size_t PACKET = 1024;
    constexpr std::size_t HEADER = 12;
    constexpr std::size_t TRAILER = 4;
    constexpr std::size_t HEAD = PACKET;                 // received apart: the header and the first payload bytes
    constexpr std::size_t HEAD_PAYLOAD = HEAD - HEADER;
    constexpr std::size_t TAIL_MAX = 2 * PACKET;         // received apart: the last payload bytes and the trailer

    // The middle goes straight into the caller's buffer, at HEAD_PAYLOAD.
    struct Plan
    {
        std::size_t payload;
        std::size_t middle; // a multiple of PACKET, never 0
        std::size_t tail;
    };

    // Asserts that the frame has a middle.
    Plan plan(std::size_t payload);

    // Returns the matching header and trailer counter, or Errc::protocol_error for a malformed frame.
    result<uint8_t> frame_counter(std::span<uint8_t const> head, std::span<uint8_t const> tail);
}

#endif
