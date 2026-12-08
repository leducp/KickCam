#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <tuple>

#include "SysfsAttribute.h"
#include "kickcam/uvc/Stream.h"
#include "realsense/Metadata.h"
#include "realsense/Source.h"
#include "uvc/v4l2/Node.h"

namespace kickcam::realsense
{
    namespace
    {
        namespace fs = std::filesystem;

        constexpr std::size_t BUFFERS = 8;

        struct Mapped
        {
            uint8_t* data;
            std::size_t length;
        };

        // uvcvideo registers the metadata node immediately after its capture node on the same interface.
        std::string metadata_node(int fd)
        {
            fs::path const node = uvc::v4l2::sysfs_of(fd);
            std::string const index = attribute(node / "index");
            int number = 0;
            std::from_chars(index.data(), index.data() + index.size(), number);
            std::string const next = std::to_string(number + 1);
            std::error_code error;
            for (fs::directory_iterator it{node / "device" / "video4linux", error}; not error and it != fs::directory_iterator{}; it.increment(error))
            {
                if (attribute(it->path() / "index") == next)
                {
                    return "/dev/" + it->path().filename().string();
                }
            }
            return {};
        }

        class MetadataStream final : public Stream
        {
        public:
            MetadataStream(std::unique_ptr<uvc::Stream> frames, Source& source)
                : frames_{std::move(frames)}
                , source_{source}
            {
                source_.on_start([this] { restart(); });
            }

            ~MetadataStream() override
            {
                std::ignore = close();
            }

            // wait() counts the frames this stream returns: take only what the video stream discarded itself.
            StreamStatus current_status() const override
            {
                StreamStatus const video = frames_->status();
                return {.capture_mode = video.capture_mode, .frames_dropped = video.frames_dropped};
            }

            // Streams the D4XX metadata of fd's node. Without it, the stream goes on without metadata.
            void start_metadata(int fd)
            {
                std::string const path = metadata_node(fd);
                if (path.empty())
                {
                    return;
                }
                fd_ = ::open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
                saved_.type = V4L2_BUF_TYPE_META_CAPTURE;
                if (fd_ < 0 or not uvc::v4l2::io(fd_, VIDIOC_G_FMT, &saved_))
                {
                    stop_metadata();
                    return;
                }
                v4l2_format format = saved_;
                format.fmt.meta.dataformat = V4L2_META_FMT_D4XX;
                v4l2_requestbuffers request{};
                request.count = BUFFERS;
                request.type = V4L2_BUF_TYPE_META_CAPTURE;
                request.memory = V4L2_MEMORY_MMAP;
                if (not uvc::v4l2::io(fd_, VIDIOC_S_FMT, &format) or format.fmt.meta.dataformat != V4L2_META_FMT_D4XX
                    or not uvc::v4l2::io(fd_, VIDIOC_REQBUFS, &request))
                {
                    stop_metadata();
                    return;
                }
                for (uint32_t i = 0; i < request.count and i < BUFFERS; ++i)
                {
                    v4l2_buffer buffer{};
                    buffer.type = V4L2_BUF_TYPE_META_CAPTURE;
                    buffer.memory = V4L2_MEMORY_MMAP;
                    buffer.index = i;
                    if (not uvc::v4l2::io(fd_, VIDIOC_QUERYBUF, &buffer))
                    {
                        stop_metadata();
                        return;
                    }
                    void* data = ::mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, buffer.m.offset);
                    if (data == MAP_FAILED)
                    {
                        stop_metadata();
                        return;
                    }
                    mapped_[i] = {static_cast<uint8_t*>(data), buffer.length};
                    ++buffers_;
                    if (not uvc::v4l2::io(fd_, VIDIOC_QBUF, &buffer))
                    {
                        stop_metadata();
                        return;
                    }
                }
                int type = V4L2_BUF_TYPE_META_CAPTURE;
                if (not uvc::v4l2::io(fd_, VIDIOC_STREAMON, &type))
                {
                    stop_metadata();
                }
            }

            void queue(std::span<uint8_t> buffer) override
            {
                frames_->queue(buffer);
            }

            result<Frame> next_frame(nanoseconds timeout) override
            {
                auto frame = frames_->wait(timeout);
                if (frame and fd_ >= 0)
                {
                    drain(*frame);
                }
                return frame;
            }

            result<void> close() override
            {
                if (closed_)
                {
                    return {};
                }
                source_.on_start({});
                auto done = frames_->close();
                stop_metadata();
                closed_ = done.has_value();
                return done;
            }

            result<Metadata> metadata(uint64_t block_id) const override
            {
                if (failure_)
                {
                    return std::unexpected(failure_);
                }
                return pairing_.metadata(block_id);
            }

        private:
            // The metadata node is drained after each frame: only the frames tell when to wait.
            Readiness current_readiness() const override
            {
                return readiness(*frames_);
            }

            // V4L2 reuses sequence numbers after an acquisition restarts. Discard old metadata.
            void restart()
            {
                if (fd_ >= 0)
                {
                    v4l2_buffer buffer{};
                    buffer.type = V4L2_BUF_TYPE_META_CAPTURE;
                    buffer.memory = V4L2_MEMORY_MMAP;
                    for (std::size_t i = 0; i < buffers_ and uvc::v4l2::io(fd_, VIDIOC_DQBUF, &buffer); ++i)
                    {
                        requeue(buffer);
                    }
                }
                pairing_.clear();
            }

            void requeue(v4l2_buffer& buffer)
            {
                auto done = uvc::v4l2::io(fd_, VIDIOC_QBUF, &buffer);
                if (not done)
                {
                    fail(done.error());
                }
            }

            void fail(std::error_code error)
            {
                failure_ = error;
                stop_metadata();
            }

            // uvcvideo completes metadata before video for the same sequence. Drain at most the queued buffers to bound
            // wait(0).
            void drain(Frame& frame)
            {
                v4l2_buffer buffer{};
                buffer.type = V4L2_BUF_TYPE_META_CAPTURE;
                buffer.memory = V4L2_MEMORY_MMAP;
                for (std::size_t i = 0; i < buffers_ and fd_ >= 0; ++i)
                {
                    auto dequeued = uvc::v4l2::io(fd_, VIDIOC_DQBUF, &buffer);
                    if (not dequeued)
                    {
                        if (dequeued.error() != std::errc::resource_unavailable_try_again)
                        {
                            fail(dequeued.error());
                        }
                        break;
                    }
                    Mapped const& mapped = mapped_[buffer.index];
                    auto parsed = parse_metadata(std::span<uint8_t const>{mapped.data, std::min<std::size_t>(buffer.bytesused, mapped.length)});
                    uint32_t const sequence = buffer.sequence;
                    bool const damaged = (buffer.flags & V4L2_BUF_FLAG_ERROR) != 0;
                    requeue(buffer);
                    if (parsed and not damaged)
                    {
                        pairing_.receive(sequence, *parsed);
                    }
                }
                pairing_.deliver(frame);
            }

            void stop_metadata()
            {
                if (fd_ < 0)
                {
                    return;
                }
                int type = V4L2_BUF_TYPE_META_CAPTURE;
                std::ignore = uvc::v4l2::io(fd_, VIDIOC_STREAMOFF, &type);
                for (std::size_t i = 0; i < buffers_; ++i)
                {
                    ::munmap(mapped_[i].data, mapped_[i].length);
                }
                v4l2_requestbuffers release{};
                release.type = V4L2_BUF_TYPE_META_CAPTURE;
                release.memory = V4L2_MEMORY_MMAP;
                std::ignore = uvc::v4l2::io(fd_, VIDIOC_REQBUFS, &release);
                if (saved_.fmt.meta.dataformat != 0)
                {
                    std::ignore = uvc::v4l2::io(fd_, VIDIOC_S_FMT, &saved_);
                }
                ::close(fd_);
                fd_ = -1;
                buffers_ = 0;
            }

            std::unique_ptr<uvc::Stream> frames_;
            Source& source_;
            int fd_{-1};
            v4l2_format saved_{};
            std::array<Mapped, BUFFERS> mapped_{};
            std::size_t buffers_{0};
            Pairing pairing_;
            std::error_code failure_;
            bool closed_{false};
        };
    }

    result<std::unique_ptr<Stream>> stream_of(Source& source)
    {
        auto frames = uvc::Stream::open(source.node());
        if (not frames)
        {
            return std::unexpected(frames.error());
        }
        auto stream = std::make_unique<MetadataStream>(std::move(*frames), source);
        stream->start_metadata(source.node().fd());
        return stream;
    }
}
