#include <algorithm>
#include <cstdlib>
#include <thread>

#include "kickcam/duration.h"
#include "realsense/Xu.h"

namespace kickcam::realsense
{
    namespace
    {
        constexpr nanoseconds READY_TIMEOUT = 1s;
        constexpr nanoseconds POLL_PERIOD = 10ms;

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

    result<void> when_ready(std::function<result<void>()> const& query)
    {
        auto const deadline = steady_clock::now() + READY_TIMEOUT;
        while (true)
        {
            auto done = query();
            if (done or done.error() != Errc::busy)
            {
                return done;
            }
            if (steady_clock::now() > deadline)
            {
                return make_unexpected(Errc::timeout);
            }
            std::this_thread::sleep_for(POLL_PERIOD);
        }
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
