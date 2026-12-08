#ifndef KICKCAM_TESTS_COMMON_ALLOCATIONS_H
#define KICKCAM_TESTS_COMMON_ALLOCATIONS_H

#include <cstddef>

namespace kickcam
{
    // Counts allocations on the calling thread only.
    std::size_t allocations();
}

#endif
