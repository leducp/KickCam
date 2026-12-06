#include <algorithm>
#include <cstdlib>
#include <new>

#include "common/allocations.h"

namespace
{
    thread_local std::size_t count = 0;
}

namespace kickcam
{
    std::size_t allocations()
    {
        return count;
    }
}

void* operator new(std::size_t size, std::nothrow_t const&) noexcept
{
    ++count;
    return std::malloc(std::max<std::size_t>(size, 1));
}

void* operator new(std::size_t size)
{
    void* memory = operator new(size, std::nothrow);
    if (memory == nullptr)
    {
        std::abort();
    }
    return memory;
}

// GCC sees the free of a pointer from operator new, which this replacement takes from malloc.
#if defined(__GNUC__) and not defined(__clang__)
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif

void operator delete(void* memory) noexcept
{
    std::free(memory);
}

void operator delete(void* memory, std::size_t) noexcept
{
    std::free(memory);
}

void operator delete(void* memory, std::nothrow_t const&) noexcept
{
    std::free(memory);
}
