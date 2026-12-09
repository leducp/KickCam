#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdarg>
#include <ctime>
#include <utility>

#include "FakeDriver.h"

namespace kickcam::uvc::v4l2
{
    namespace
    {
        constexpr uint32_t SPACING = 4096; // between the offsets of driver buffers, as mmap needs

        int fail(int error)
        {
            errno = error;
            return -1;
        }
    }

    FakeDriver* fake_driver = nullptr;

    FakeDriver::FakeDriver()
        : fd{::memfd_create("v4l2", 0)}
    {
    }

    int FakeDriver::handle(unsigned long request, void* argument)
    {
        switch (request)
        {
            case VIDIOC_G_FMT:
            {
                auto* format = static_cast<v4l2_format*>(argument);
                format->fmt.pix.width = FAKE_WIDTH;
                format->fmt.pix.height = FAKE_HEIGHT;
                format->fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
                format->fmt.pix.bytesperline = FAKE_WIDTH * 2;
                format->fmt.pix.sizeimage = FAKE_SIZE;
                return 0;
            }
            case VIDIOC_S_FMT:
            case VIDIOC_S_PARM:
            {
                // uvcvideo refuses a format change while buffers are allocated.
                if (other_owner or not pointers.empty())
                {
                    return fail(EBUSY);
                }
                return 0;
            }
            case VIDIOC_REQBUFS:
            {
                auto* buffers = static_cast<v4l2_requestbuffers*>(argument);
                if (other_owner or streaming)
                {
                    return fail(EBUSY);
                }
                if (buffers->memory == V4L2_MEMORY_USERPTR and not userptr)
                {
                    return fail(EINVAL);
                }
                if (buffers->count == 0 and release_error != 0)
                {
                    return fail(std::exchange(release_error, 0));
                }
                // vb2 refuses to reallocate buffers that are still mapped.
                if (buffers->count != 0 and memory == V4L2_MEMORY_MMAP and not pointers.empty())
                {
                    return fail(EBUSY);
                }
                memory = buffers->memory;
                queued.clear();
                done.clear();
                if (buffers->count != 0)
                {
                    buffers->count = std::min(buffers->count, userptr_granted);
                    if (memory == V4L2_MEMORY_MMAP)
                    {
                        buffers->count = mmap_granted;
                        ::ftruncate(fd, buffers->count * SPACING);
                    }
                }
                pointers.assign(buffers->count, nullptr);
                return 0;
            }
            case VIDIOC_QUERYBUF:
            {
                auto* buffer = static_cast<v4l2_buffer*>(argument);
                if (buffer->index >= pointers.size())
                {
                    return fail(EINVAL);
                }
                buffer->length = FAKE_SIZE;
                buffer->m.offset = buffer->index * SPACING;
                return 0;
            }
            case VIDIOC_QBUF:
            {
                auto* buffer = static_cast<v4l2_buffer*>(argument);
                if (qbuf_error != 0)
                {
                    return fail(qbuf_error);
                }
                if (memory == V4L2_MEMORY_USERPTR and buffer->m.userptr % userptr_alignment != 0)
                {
                    return fail(EINVAL);
                }
                if (buffer->index >= pointers.size() or (memory == V4L2_MEMORY_USERPTR and buffer->length < FAKE_SIZE))
                {
                    return fail(EINVAL);
                }
                if (memory == V4L2_MEMORY_USERPTR)
                {
                    pointers[buffer->index] = reinterpret_cast<uint8_t*>(buffer->m.userptr);
                }
                queued.push_back(buffer->index);
                return 0;
            }
            case VIDIOC_DQBUF:
            {
                if (done.empty())
                {
                    return fail(EAGAIN);
                }
                *static_cast<v4l2_buffer*>(argument) = done.front();
                done.pop_front();
                return 0;
            }
            case VIDIOC_STREAMON:
            {
                if (other_owner)
                {
                    return fail(EBUSY);
                }
                if (streamon_error != 0)
                {
                    return fail(std::exchange(streamon_error, 0));
                }
                streaming = true;
                return 0;
            }
            case VIDIOC_STREAMOFF:
            {
                if (streamoff_error != 0)
                {
                    return fail(std::exchange(streamoff_error, 0));
                }
                streaming = false;
                queued.clear();
                done.clear();
                return 0;
            }
            case VIDIOC_S_EXT_CTRLS:
            {
                if (control_error != 0)
                {
                    return fail(control_error);
                }
                auto* written = static_cast<v4l2_ext_controls*>(argument);
                controls[written->controls[0].id] = written->controls[0].value64;
                return 0;
            }
            case VIDIOC_G_EXT_CTRLS:
            {
                auto* read = static_cast<v4l2_ext_controls*>(argument);
                auto const found = controls.find(read->controls[0].id);
                read->controls[0].value64 = 0;
                if (found != controls.end())
                {
                    read->controls[0].value64 = found->second;
                }
                return 0;
            }
            case VIDIOC_QUERY_EXT_CTRL:
            {
                static_cast<v4l2_query_ext_ctrl*>(argument)->flags = 0;
                return 0;
            }
            default:
            {
                return fail(ENOTTY);
            }
        }
    }

    void FakeDriver::capture()
    {
        uint32_t const number = sequence++;
        if (not streaming or queued.empty())
        {
            return;
        }
        uint32_t const index = queued.front();
        queued.pop_front();
        std::vector<uint8_t> const bytes(FAKE_SIZE, static_cast<uint8_t>(number));
        if (memory == V4L2_MEMORY_MMAP)
        {
            ::pwrite(fd, bytes.data(), bytes.size(), index * SPACING);
        }
        else
        {
            std::ranges::copy(bytes, pointers[index]);
        }
        timespec now{};
        ::clock_gettime(CLOCK_MONOTONIC, &now);
        v4l2_buffer buffer{};
        buffer.index = index;
        buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buffer.memory = memory;
        buffer.bytesused = FAKE_SIZE + overrun;
        buffer.flags = timestamp_flags;
        buffer.sequence = number;
        buffer.timestamp.tv_sec = now.tv_sec;
        buffer.timestamp.tv_usec = now.tv_nsec / 1000;
        done.push_back(buffer);
    }

    std::size_t FakeDriver::allocated() const
    {
        return pointers.size();
    }
}

// This ioctl override forwards calls for other devices to the kernel.
extern "C" int ioctl(int fd, unsigned long request, ...) noexcept
{
    va_list arguments;
    va_start(arguments, request);
    void* argument = va_arg(arguments, void*);
    va_end(arguments);
    auto* driver = kickcam::uvc::v4l2::fake_driver;
    if (driver != nullptr and fd == driver->fd)
    {
        return driver->handle(request, argument);
    }
    return static_cast<int>(::syscall(SYS_ioctl, fd, request, argument));
}
