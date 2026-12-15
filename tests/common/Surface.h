#ifndef KICKCAM_TESTS_COMMON_SURFACE_H
#define KICKCAM_TESTS_COMMON_SURFACE_H

#include <cstddef>
#include <cstdint>
#include <span>

#include "kickcam/processing/VulkanDemosaic.h"

struct NvBufSurface;

namespace kickcam
{
    // A dma-buf for YUYV rows at a pitch: on Jetson a pitch-linear NvBufSurface, as NVENC takes it, where the build
    // finds nvbufsurface.h (nvidia-l4t-jetson-multimedia-api); elsewhere a memfd exported by /dev/udmabuf. Invalid
    // when the allocation fails, such as without access to /dev/udmabuf.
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
#ifdef KICKCAM_NVBUFSURFACE
        NvBufSurface* surface_{};
#else
        int memfd_{-1};
        int dma_buf_{-1};
        std::size_t size_{};
        uint32_t pitch_{};
        uint8_t* mapped_{};
#endif
    };
}

#endif
