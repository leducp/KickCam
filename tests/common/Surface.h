#ifndef KICKCAM_TESTS_COMMON_SURFACE_H
#define KICKCAM_TESTS_COMMON_SURFACE_H

#include <cstdint>
#include <span>

#include "kickcam/processing/VulkanDemosaic.h"

struct NvBufSurface;

namespace kickcam
{
    // A pitch-linear YUYV NvBufSurface on Jetson, as NVENC takes it: a dma-buf. Invalid where the build lacks
    // nvbufsurface.h (nvidia-l4t-jetson-multimedia-api) or the allocation fails.
    class Surface
    {
    public:
        Surface(uint32_t width, uint32_t height);
        Surface(Surface const&) = delete;
        Surface& operator=(Surface const&) = delete;
        ~Surface();

        bool valid() const;

        // The descriptor, offset and pitch of its plane.
        processing::DmaBufImage image() const;

        // The plane for the CPU, every byte of every row; unmap before the GPU writes again.
        std::span<uint8_t> map();
        void unmap();

    private:
        NvBufSurface* surface_{};
    };
}

#endif
