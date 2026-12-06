#ifndef KICKCAM_TESTS_COMMON_ALLOCATIONS_H
#define KICKCAM_TESTS_COMMON_ALLOCATIONS_H

#include <cstddef>

namespace kickcam
{
    // operator new calls of the calling thread so far, so that a fake device's thread does not count.
    std::size_t allocations();
}

#endif
