#include <gtest/gtest.h>

#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstdarg>
#include <ctime>
#include <deque>
#include <thread>
#include <utility>
#include <vector>

#include "common/helpers.h"
#include "uvc/Registers.h"
#include "uvc/v4l2/Node.h"
#include "uvc/v4l2/Stream.h"

using namespace kickcam;
using namespace kickcam::uvc;

static_assert(Waitable<uvc::Stream>);

namespace
{
    constexpr uint32_t WIDTH = 64;
    constexpr uint32_t HEIGHT = 8;
    constexpr uint32_t SIZE = WIDTH * HEIGHT * 2;
    constexpr uint32_t SPACING = 4096; // between the offsets of driver buffers, as mmap needs

    // A V4L2 capture driver behind a memfd: the buffers of MMAP are its pages. Frames come only from capture().
    class FakeDriver
    {
    public:
        FakeDriver()
            : fd{::memfd_create("v4l2", 0)}
        {
        }

        int handle(unsigned long request, void* argument)
        {
            switch (request)
            {
                case VIDIOC_G_FMT:
                {
                    auto* format = static_cast<v4l2_format*>(argument);
                    format->fmt.pix.width = WIDTH;
                    format->fmt.pix.height = HEIGHT;
                    format->fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
                    format->fmt.pix.bytesperline = WIDTH * 2;
                    format->fmt.pix.sizeimage = SIZE;
                    return 0;
                }
                case VIDIOC_REQBUFS:
                {
                    auto* buffers = static_cast<v4l2_requestbuffers*>(argument);
                    if (streaming)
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
                    buffer->length = SIZE;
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
                    if (buffer->index >= pointers.size() or (memory == V4L2_MEMORY_USERPTR and buffer->length < SIZE))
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
                default:
                {
                    return fail(ENOTTY);
                }
            }
        }

        // The oldest queued buffer takes the next frame, every byte its sequence number; dropped without one.
        void capture()
        {
            uint32_t const number = sequence++;
            if (not streaming or queued.empty())
            {
                return;
            }
            uint32_t const index = queued.front();
            queued.pop_front();
            std::vector<uint8_t> const bytes(SIZE, static_cast<uint8_t>(number));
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
            buffer.bytesused = SIZE;
            buffer.flags = V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC;
            buffer.sequence = number;
            buffer.timestamp.tv_sec = now.tv_sec;
            buffer.timestamp.tv_usec = now.tv_nsec / 1000;
            done.push_back(buffer);
        }

        int fd;
        uint32_t mmap_granted{4};
        uint32_t userptr_granted{32};
        int qbuf_error{0};
        int streamoff_error{0}; // once
        bool streaming{false};

    private:
        static int fail(int error)
        {
            errno = error;
            return -1;
        }

        uint32_t memory{0};
        std::vector<uint8_t*> pointers;
        std::deque<uint32_t> queued;
        std::deque<v4l2_buffer> done;
        uint32_t sequence{0};
    };

    FakeDriver* driver = nullptr;
}

// Every ioctl of the test binary comes here: the fake driver's, and the others, passed on to the kernel.
extern "C" int ioctl(int fd, unsigned long request, ...) noexcept
{
    va_list arguments;
    va_start(arguments, request);
    void* argument = va_arg(arguments, void*);
    va_end(arguments);
    if (driver != nullptr and fd == driver->fd)
    {
        return driver->handle(request, argument);
    }
    return static_cast<int>(::syscall(SYS_ioctl, fd, request, argument));
}

namespace
{
    class UvcNodeStream : public testing::Test
    {
    protected:
        void SetUp() override
        {
            driver = &fake;
        }

        void TearDown() override
        {
            stream.reset();
            node.reset();
            driver = nullptr;
        }

        void open(bool copy)
        {
            node = std::make_unique<v4l2::Node>(fake.fd, Model{}, std::vector<uint32_t>{});
            auto opened = v4l2::open_stream(*node, copy);
            ASSERT_TRUE(opened);
            stream = std::move(*opened);
            EXPECT_EQ(stream->copies(), copy);
        }

        result<void> command(std::string_view name)
        {
            std::array<uint8_t, 4> const one{1, 0, 0, 0};
            return node->write(node->registers().address(name), one);
        }

        std::span<uint8_t> buffer()
        {
            buffers.emplace_back(SIZE, 0xEE);
            return buffers.back();
        }

        FakeDriver fake;
        std::deque<std::vector<uint8_t>> buffers;
        std::unique_ptr<v4l2::Node> node;
        std::unique_ptr<v4l2::Stream> stream;
    };
}

TEST_F(UvcNodeStream, CopiesFromMoreDriverBuffersThanAskedFor)
{
    fake.mmap_granted = 8;
    open(true);
    stream->queue(buffer());
    ASSERT_TRUE(command("AcquisitionStart"));
    fake.capture();
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->buffer.data(), buffers[0].data());
    EXPECT_EQ(frame->buffer[SIZE - 1], 0);
}

TEST_F(UvcNodeStream, BuffersBeyondTheDriverIndicesWaitForAFreeOne)
{
    fake.userptr_granted = 2;
    open(false);
    for (int i = 0; i < 3; ++i)
    {
        stream->queue(buffer());
    }
    ASSERT_TRUE(command("AcquisitionStart"));
    for (std::size_t number = 0; number < 6; ++number)
    {
        fake.capture();
        auto frame = stream->wait(0ns);
        ASSERT_TRUE(frame) << frame.error().message();
        EXPECT_EQ(frame->status, FrameStatus::complete);
        EXPECT_EQ(frame->buffer.data(), buffers[number % 3].data());
        EXPECT_EQ(frame->buffer[0], number);
        stream->queue(frame->buffer);
    }
}

TEST_F(UvcNodeStream, ADriverThatDoesNotStopKeepsTheBuffers)
{
    open(false);
    stream->queue(buffer());
    ASSERT_TRUE(command("AcquisitionStart"));
    fake.streamoff_error = EIO;
    EXPECT_EQ(error_of(command("AcquisitionStop")), Errc::device_error);
    EXPECT_TRUE(fake.streaming);
    fake.capture();
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->buffer.data(), buffers[0].data());

    stream->queue(frame->buffer);
    fake.streamoff_error = EIO;
    EXPECT_EQ(error_of(stream->close()), std::errc::io_error);
    EXPECT_TRUE(fake.streaming);
    EXPECT_TRUE(stream->close());
    EXPECT_FALSE(fake.streaming);
}

TEST_F(UvcNodeStream, ACopyDropsFramesThatStartedBeforeAnyBuffer)
{
    open(true);
    ASSERT_TRUE(command("AcquisitionStart"));
    fake.capture();
    std::this_thread::sleep_for(1ms);
    stream->queue(buffer());
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::timeout);
    fake.capture();
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->buffer[0], 1);
}

TEST_F(UvcNodeStream, ACopyReportsADriverBufferItCannotGiveBack)
{
    open(true);
    stream->queue(buffer());
    ASSERT_TRUE(command("AcquisitionStart"));
    fake.capture();
    fake.qbuf_error = ENODEV;
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::min());
    EXPECT_EQ(error_of(stream->wait(0ns)), Errc::device_lost);
}

TEST_F(UvcNodeStream, ReadinessPollsTheNodeOnlyWhileADequeueCanProgress)
{
    open(false);
    stream->queue(buffer());
    EXPECT_EQ(polled(*stream), -1);
    ASSERT_TRUE(command("AcquisitionStart"));
    EXPECT_EQ(polled(*stream), fake.fd);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::max());

    fake.capture();
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame);
    EXPECT_EQ(polled(*stream), -1);
    stream->queue(frame->buffer);
    EXPECT_EQ(polled(*stream), fake.fd);

    ASSERT_TRUE(command("AcquisitionStop"));
    EXPECT_EQ(polled(*stream), -1);
}

TEST_F(UvcNodeStream, ACopyPollsTheNodeWithoutBuffers)
{
    open(true);
    ASSERT_TRUE(command("AcquisitionStart"));
    EXPECT_EQ(polled(*stream), fake.fd);
}

TEST_F(UvcNodeStream, ARejectedBufferIsDueAtOnce)
{
    open(false);
    stream->queue(buffer().first(SIZE - 1));
    ASSERT_TRUE(command("AcquisitionStart"));
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::min());
    auto frame = stream->wait(0ns);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->status, FrameStatus::too_large);
    EXPECT_EQ(readiness(*stream).due, steady_clock::time_point::max());
}
