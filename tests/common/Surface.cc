#include "Surface.h"

#ifdef KICKCAM_NVBUFSURFACE
#include <nvbufsurface.h>
#else
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <linux/udmabuf.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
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

    bool Surface::valid() const
    {
        return surface_ != nullptr;
    }
#else
    Surface::Surface(uint32_t width, uint32_t height)
        : pitch_{(2 * width + 255) / 256 * 256}
    {
        std::size_t const page = static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
        size_ = (std::size_t{pitch_} * height + page - 1) / page * page;
        memfd_ = ::memfd_create("kickcam-surface", MFD_ALLOW_SEALING | MFD_CLOEXEC);
        if (memfd_ < 0 or ::ftruncate(memfd_, static_cast<off_t>(size_)) != 0)
        {
            return;
        }
        // udmabuf refuses a memfd that could still shrink.
        if (::fcntl(memfd_, F_ADD_SEALS, F_SEAL_SHRINK) != 0)
        {
            return;
        }
        int const device = ::open("/dev/udmabuf", O_RDWR | O_CLOEXEC);
        if (device < 0)
        {
            return;
        }
        udmabuf_create create{};
        create.memfd = static_cast<uint32_t>(memfd_);
        create.flags = UDMABUF_FLAGS_CLOEXEC;
        create.size = size_;
        dma_buf_ = ::ioctl(device, UDMABUF_CREATE, &create);
        ::close(device);
    }

    Surface::~Surface()
    {
        if (dma_buf_ >= 0)
        {
            ::close(dma_buf_);
        }
        if (memfd_ >= 0)
        {
            ::close(memfd_);
        }
    }

    processing::DmaBufImage Surface::image() const
    {
        return {dma_buf_, 0, pitch_};
    }

    std::span<uint8_t> Surface::map()
    {
        void* mapped = ::mmap(nullptr, size_, PROT_READ | PROT_WRITE, MAP_SHARED, memfd_, 0);
        if (mapped == MAP_FAILED)
        {
            return {};
        }
        mapped_ = static_cast<uint8_t*>(mapped);
        dma_buf_sync sync{DMA_BUF_SYNC_START | DMA_BUF_SYNC_RW};
        ::ioctl(dma_buf_, DMA_BUF_IOCTL_SYNC, &sync);
        return {mapped_, size_};
    }

    void Surface::unmap()
    {
        dma_buf_sync sync{DMA_BUF_SYNC_END | DMA_BUF_SYNC_RW};
        ::ioctl(dma_buf_, DMA_BUF_IOCTL_SYNC, &sync);
        ::munmap(mapped_, size_);
        mapped_ = nullptr;
    }

    bool Surface::valid() const
    {
        return dma_buf_ >= 0;
    }
#endif
}
