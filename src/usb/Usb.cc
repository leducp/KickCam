#include <algorithm>

#include "usb/Usb.h"

namespace kickcam::usb
{
    void Usb::keep(std::vector<uint8_t> storage)
    {
        kept_.push_back(std::move(storage));
    }

    bool Usb::stranded() const
    {
        return not kept_.empty();
    }

    result<void> check_in_flight(std::size_t requested, std::size_t limit)
    {
        if (requested != 0 and requested < IN_FLIGHT_MIN)
        {
            return make_unexpected(Errc::out_of_range);
        }
        if (limit != 0 and requested >= limit)
        {
            return std::unexpected(std::make_error_code(std::errc::not_enough_memory));
        }
        return {};
    }

    std::size_t in_flight(std::size_t requested, std::size_t frame_bytes, std::size_t limit)
    {
        if (requested != 0)
        {
            return requested;
        }
        std::size_t budget = std::max(IN_FLIGHT_MIN, 2 * frame_bytes);
        if (limit != 0)
        {
            budget = std::min(budget, limit / 2);
        }
        return budget;
    }
}
