#ifndef KICKCAM_U3V_PLAN_H
#define KICKCAM_U3V_PLAN_H

#include <cstddef>
#include <cstdint>

#include "kickcam/Error.h"

namespace kickcam::u3v
{
    struct Required
    {
        uint32_t info;    // SI Info: bits 24-31 give the alignment
        uint64_t payload;
        uint32_t leader;
        uint32_t trailer;
    };

    // SIRM block order is leader, count full payload transfers, final1, final2 and trailer. A zero size omits that
    // transfer.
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

    // Zero in_flight selects two blocks, capped at half the usbfs limit (0 means unlimited). Returns
    // Errc::protocol_error if alignment exceeds 64 KiB or a required leader or trailer 65535 bytes, Errc::out_of_range
    // if a size cannot fit a transfer or the largest transfer exceeds transfer_size or the budget, and
    // std::errc::not_enough_memory if in_flight reaches the limit.
    result<Plan> make_plan(Required const& required, uint16_t packet_size, std::size_t transfer_size, std::size_t in_flight,
                           std::size_t limit);

    std::size_t transfers(Plan const& plan);

    uint64_t round_up(uint64_t size, uint64_t multiple);
}

#endif
