#include <cassert>

#include "playerone/Framing.h"

namespace kickcam::playerone
{
    Plan plan(std::size_t payload)
    {
        std::size_t const total = payload + HEADER + TRAILER;
        std::size_t const packets = (total + PACKET - 1) / PACKET;
        std::size_t const last = total - (packets - 1) * PACKET;
        // The trailer must lie whole in the tail: a last packet under 4 bytes takes the packet before it along.
        std::size_t tail = last;
        if (last < TRAILER)
        {
            tail += PACKET;
        }
        assert(total > HEAD + tail);
        return Plan{payload, total - HEAD - tail, tail};
    }

    result<uint8_t> frame_counter(std::span<uint8_t const> head, std::span<uint8_t const> tail)
    {
        assert(head.size() >= HEADER and tail.size() >= TRAILER);
        std::span<uint8_t const> const trailer = tail.last(TRAILER);
        if (head[0] != 0x77 or head[1] != 0xee or head[3] != 0x0c or trailer[0] != 0x04 or trailer[2] != 0x55
            or trailer[3] != 0xaa or head[2] != trailer[1])
        {
            return make_unexpected(Errc::protocol_error);
        }
        return head[2];
    }
}
