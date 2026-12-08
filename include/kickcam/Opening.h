#ifndef KICKCAM_OPENING_H
#define KICKCAM_OPENING_H

#include <memory>
#include <system_error>

#include "kickcam/Error.h"
#include "kickcam/Readiness.h"
#include "kickcam/duration.h"

namespace kickcam
{
    // The part of an open that waits for the device. Only a finished open yields the device.
    template<typename D, typename E = std::error_code>
    class Opening
    {
    public:
        virtual ~Opening() = default;

        // Runs what is due, at most one device transaction. Errc::busy: step again from ready_at(). Errc::again: step
        // again at once. Returns the complete device once; any other error ends the open. Stepping after that asserts.
        virtual result<std::unique_ptr<D>, E> step() = 0;

        // When the next step can progress; min when the device does not say.
        virtual steady_clock::time_point ready_at() const = 0;

        // No descriptor; due at ready_at(), which has passed after Errc::again.
        friend Readiness readiness(Opening const& opening)
        {
            return {{}, opening.ready_at()};
        }
    };
}

#endif
