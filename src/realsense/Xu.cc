#include <algorithm>
#include <cstdlib>

#include "realsense/Xu.h"

namespace kickcam::realsense
{
    namespace
    {
        bool allowed(uint8_t unit, uint8_t selector, uint8_t request, std::size_t size)
        {
            if (unit != DEPTH_UNIT and unit != COLOR_UNIT)
            {
                return false;
            }
            if (unit == DEPTH_UNIT and selector == selector::HARDWARE_MONITOR)
            {
                return false;
            }
            if (request >= request::GET_CUR and request <= request::GET_DEF)
            {
                return true;
            }
            if (request != request::SET_CUR or unit != DEPTH_UNIT)
            {
                return false;
            }
            return std::ranges::any_of(SETTABLE, [&](Settable const& entry)
            {
                return entry.selector == selector and entry.size == size;
            });
        }
    }

    std::error_code mapped(std::error_code error)
    {
        if (error == std::errc::device_or_resource_busy)
        {
            return Errc::busy;
        }
        return error;
    }

    Xu::Xu(Query query)
        : query_{std::move(query)}
    {
    }

    result<void> Xu::query(uint8_t unit, uint8_t selector, uint8_t request, std::span<uint8_t> data)
    {
        if (not allowed(unit, selector, request, data.size()))
        {
            std::abort();
        }
        return query_(unit, selector, request, data);
    }
}
