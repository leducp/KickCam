#ifndef KICKCAM_U3V_PLAN_H
#define KICKCAM_U3V_PLAN_H

#include <cstddef>
#include <cstdint>

#include "kickcam/Error.h"

namespace kickcam::u3v
{
    // What SIRM reports.
    struct Required
    {
        uint32_t info;    // SI Info: bits 24-31 give the alignment
        uint64_t payload;
        uint32_t leader;
        uint32_t trailer;
    };

    // The transfers of one block, as SIRM is programmed: leader, count transfers of transfer bytes, final1, final2,
    // trailer; a zero size omits its transfer.
    struct Plan
    {
        uint64_t payload;
        uint32_t alignment;
        uint32_t leader;
        uint32_t transfer;
        uint32_t count;
        uint32_t final1;
        uint32_t final2;
        uint32_t trailer;
        std::size_t budget; // bytes of transfers in flight
    };

    // in_flight 0 takes two blocks, at most half of limit; limit is the usbfs budget, 0 for none. Fails with
    // Errc::protocol_error for an alignment beyond 32 bits, Errc::out_of_range when transfer_size or the budget cannot
    // hold the largest transfer or a size does not fit a transfer, std::errc::not_enough_memory when in_flight is not
    // below limit.
    result<Plan> make_plan(Required const& required, uint16_t packet_size, std::size_t transfer_size, std::size_t in_flight,
                           std::size_t limit);

    // Transfers in a block.
    std::size_t transfers(Plan const& plan);
}

#endif
