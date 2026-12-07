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
    // When an object driven from the caller's loop has work: one of its descriptors is ready, or due has come.
    // Query it again after every step of the object.
    struct Readiness
    {
        std::span<pollfd const> fds; // the object's own, valid until its next call; a negative fd is ignored
        steady_clock::time_point due{steady_clock::time_point::max()};
    };

    // A type opts in with a readiness(T const&) found by ADL, usually a hidden friend.
    template <typename T>
    concept Waitable = requires(T const& t)
    {
        { readiness(t) } -> std::same_as<Readiness>;
    };

    constexpr std::size_t WAIT_ANY_FDS = 32;

    // Blocks until a descriptor of one of the set is ready (POLLERR, POLLHUP and POLLNVAL included), one of its due
    // times has come, or the deadline. Clears ready, then sets ready[i] for every entry with work; due times are
    // compared with the clock again after the wait. A signal ends the wait early. Asserts that ready and set have the
    // same size and that there are at most WAIT_ANY_FDS descriptors in all. Fails only when poll fails.
    result<void> wait_any(std::span<Readiness const> set, std::span<bool> ready, steady_clock::time_point deadline);
}

#endif
