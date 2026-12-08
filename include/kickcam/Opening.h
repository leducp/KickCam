#ifndef KICKCAM_OPENING_H
#define KICKCAM_OPENING_H

#include <memory>

#include "kickcam/Error.h"
#include "kickcam/Readiness.h"
#include "kickcam/duration.h"

namespace kickcam
{
    template<typename D>
    class Opening
    {
    public:
        virtual ~Opening() = default;

        // Repeat on Errc::again, or from ready_at() on Errc::busy. Stop after success or any other error.
        virtual result<std::unique_ptr<D>> step() = 0;

        // When the next step can progress; min when the device does not say.
        virtual steady_clock::time_point ready_at() const = 0;

        friend Readiness readiness(Opening const& opening)
        {
            return {{}, opening.ready_at()};
        }
    };
}

#endif
