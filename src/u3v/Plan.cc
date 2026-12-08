#include <algorithm>
#include <limits>

#include "u3v/Plan.h"

namespace kickcam::u3v
{
    namespace
    {
        // usbfs takes a transfer length as an int.
        constexpr uint64_t LARGEST = std::numeric_limits<int>::max();
        constexpr uint64_t NO_INFO_SIZE = 1024;
        // Leader and trailer carry their size in 16 bits.
        constexpr uint32_t LARGEST_INFO = 0xFFFF;
        constexpr uint32_t LARGEST_EXPONENT = 16;

        uint64_t round_down(uint64_t size, uint64_t multiple)
        {
            return size / multiple * multiple;
        }

        // A device that requires no leader or trailer may still send one.
        uint64_t info_size(uint32_t required, uint64_t alignment)
        {
            uint64_t size = required;
            if (size == 0)
            {
                size = NO_INFO_SIZE;
            }
            return round_up(size, alignment);
        }
    }

    uint64_t round_up(uint64_t size, uint64_t multiple)
    {
        return (size + multiple - 1) / multiple * multiple;
    }

    result<Plan> make_plan(Required const& required, uint16_t packet_size, std::size_t transfer_size, std::size_t in_flight,
                           std::size_t limit)
    {
        if (limit != 0 and in_flight >= limit)
        {
            return std::unexpected(std::make_error_code(std::errc::not_enough_memory));
        }
        uint32_t const exponent = required.info >> 24;
        if (exponent > LARGEST_EXPONENT or required.leader > LARGEST_INFO or required.trailer > LARGEST_INFO)
        {
            return make_unexpected(Errc::protocol_error);
        }
        if (required.payload > std::numeric_limits<uint64_t>::max() / 4)
        {
            return make_unexpected(Errc::out_of_range);
        }
        uint64_t const alignment = uint64_t{1} << exponent;
        uint64_t const unit = std::max<uint64_t>(alignment, packet_size);
        uint64_t const leader = info_size(required.leader, alignment);
        uint64_t const trailer = info_size(required.trailer, alignment);
        if (transfer_size < unit)
        {
            return make_unexpected(Errc::out_of_range);
        }

        uint64_t budget = in_flight;
        if (budget == 0)
        {
            budget = 2 * (leader + required.payload + trailer);
            if (limit != 0)
            {
                budget = std::min<uint64_t>(budget, limit / 2);
            }
        }

        uint64_t transfer = 0;
        if (required.payload >= unit)
        {
            transfer = round_down(std::min({uint64_t{transfer_size}, required.payload, budget}), unit);
        }
        uint64_t count = 0;
        if (transfer != 0)
        {
            count = required.payload / transfer;
        }
        uint64_t const rest = required.payload - count * transfer;
        uint64_t const final1 = round_down(rest, alignment);
        uint64_t final2 = 0;
        if (rest > final1)
        {
            final2 = alignment;
        }

        uint64_t const largest = std::max({leader, transfer, final1, final2, trailer});
        if (largest > budget or largest > LARGEST or count > std::numeric_limits<uint32_t>::max())
        {
            return make_unexpected(Errc::out_of_range);
        }
        return Plan{required.payload,
                    static_cast<uint32_t>(alignment),
                    static_cast<uint32_t>(leader),
                    static_cast<uint32_t>(transfer),
                    static_cast<uint32_t>(count),
                    static_cast<uint32_t>(final1),
                    static_cast<uint32_t>(final2),
                    static_cast<uint32_t>(trailer),
                    static_cast<std::size_t>(budget)};
    }

    std::size_t transfers(Plan const& plan)
    {
        std::size_t count = std::size_t{2} + plan.count;
        if (plan.final1 != 0)
        {
            ++count;
        }
        if (plan.final2 != 0)
        {
            ++count;
        }
        return count;
    }
}
