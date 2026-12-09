#ifndef KICKCAM_FRAME_BUFFER_H
#define KICKCAM_FRAME_BUFFER_H

#include <cstddef>
#include <cstdint>
#include <new>
#include <vector>

namespace kickcam
{
    constexpr std::size_t PAGE_ALIGNMENT = 4096;

    template<typename T>
    struct PageAligned
    {
        using value_type = T;

        PageAligned() = default;

        template<typename U>
        PageAligned(PageAligned<U> const&)
        {
        }

        T* allocate(std::size_t count)
        {
            return static_cast<T*>(::operator new(count * sizeof(T), std::align_val_t{PAGE_ALIGNMENT}));
        }

        void deallocate(T* data, std::size_t count)
        {
            ::operator delete(data, count * sizeof(T), std::align_val_t{PAGE_ALIGNMENT});
        }

        friend bool operator==(PageAligned, PageAligned)
        {
            return true;
        }
    };

    // A buffer to queue in a stream: zero-copy V4L2 drivers may refuse an unaligned one.
    using FrameBuffer = std::vector<uint8_t, PageAligned<uint8_t>>;
}

#endif
