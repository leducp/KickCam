#ifndef KICKCAM_READINESS_H
#define KICKCAM_READINESS_H

#include <poll.h>

#include <concepts>
#include <cstddef>
#include <span>

#include "kickcam/Error.h"
#include "kickcam/duration.h"

namespace kickcam
{
    // A ready descriptor or an expired due time signals work. Query again after each step.
    struct Readiness
    {
        std::span<pollfd const> fds; // borrowed until the object's next call. Negative fds are ignored.
        steady_clock::time_point due{steady_clock::time_point::max()}; // min() when work is due at once
    };

    template <typename T>
    concept Waitable = requires(T const& t)
    {
        { readiness(t) } -> std::same_as<Readiness>;
    };

    constexpr std::size_t WAIT_ANY_FDS = 32;

    // For an object waiting on its parts: appends part's descriptors to combined, whose fds must view the start of
    // storage, and keeps the earlier due. Storage overflow asserts.
    void combine(Readiness& combined, Readiness const& part, std::span<pollfd> storage);

    // Waits for descriptor events (including POLLERR, POLLHUP and POLLNVAL), a due time, the deadline or a signal.
    // Clears ready and marks entries with events or a due time reached by the end of the wait. Requires equal span
    // sizes and at most WAIT_ANY_FDS active descriptors (asserted). Only poll errors fail the call.
    result<void> wait_any(std::span<Readiness const> set, std::span<bool> ready, steady_clock::time_point deadline);
}

#endif
