#include "Surface.h"

#ifdef KICKCAM_NVBUFSURFACE
#include <nvbufsurface.h>
#endif

namespace kickcam
{
#ifdef KICKCAM_NVBUFSURFACE
    Surface::Surface(uint32_t width, uint32_t height)
    {
        NvBufSurfaceCreateParams params{};
        params.width = width;
        params.height = height;
        params.colorFormat = NVBUF_COLOR_FORMAT_YUYV;
        params.layout = NVBUF_LAYOUT_PITCH;
        params.memType = NVBUF_MEM_SURFACE_ARRAY;
        if (NvBufSurfaceCreate(&surface_, 1, &params) != 0)
        {
            surface_ = nullptr;
            return;
        }
        // The sync calls refuse a buffer past numFilled, which creation leaves at 0.
        surface_->numFilled = 1;
    }

    Surface::~Surface()
    {
        if (surface_ != nullptr)
        {
            NvBufSurfaceDestroy(surface_);
        }
    }

    processing::DmaBufImage Surface::image() const
    {
        NvBufSurfaceParams const& plane = surface_->surfaceList[0];
        return {static_cast<int>(plane.bufferDesc), plane.planeParams.offset[0], plane.planeParams.pitch[0]};
    }

    std::span<uint8_t> Surface::map()
    {
        if (NvBufSurfaceMap(surface_, 0, 0, NVBUF_MAP_READ_WRITE) != 0 or NvBufSurfaceSyncForCpu(surface_, 0, 0) != 0)
        {
            return {};
        }
        NvBufSurfaceParams const& plane = surface_->surfaceList[0];
        return {static_cast<uint8_t*>(plane.mappedAddr.addr[0]), plane.planeParams.psize[0]};
    }

    void Surface::unmap()
    {
        NvBufSurfaceSyncForDevice(surface_, 0, 0);
        NvBufSurfaceUnMap(surface_, 0, 0);
    }
#else
    Surface::Surface(uint32_t, uint32_t)
    {
    }

    Surface::~Surface() = default;

    processing::DmaBufImage Surface::image() const
    {
        return {-1, 0, 0};
    }

    std::span<uint8_t> Surface::map()
    {
        return {};
    }

    void Surface::unmap()
    {
    }
#endif

    bool Surface::valid() const
    {
        return surface_ != nullptr;
    }
}
