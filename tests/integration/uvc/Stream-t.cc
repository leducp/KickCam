#include <gtest/gtest.h>

#include <format>
#include <print>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/uvc/Camera.h"
#include "kickcam/uvc/Discovery.h"
#include "kickcam/uvc/Stream.h"
#include "uvc/v4l2/Stream.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::genapi;

namespace
{
    constexpr nanoseconds FRAME_TIMEOUT = 3s;

    // Leaves out a source another application streams from, such as a camera in a video call: it refuses a stream.
    std::vector<std::string> source_ids()
    {
        std::vector<std::string> ids;
        auto found = uvc::discover();
        if (not found)
        {
            return ids;
        }
        for (uvc::Discovered const& source : *found)
        {
            auto camera = uvc::Camera::open(source.id);
            if (camera)
            {
                auto stream = uvc::Stream::open(camera->device());
                if (not stream and stream.error() == Errc::access_denied)
                {
                    std::println("skipping {}: another application streams from it", source.id);
                    continue;
                }
            }
            ids.push_back(source.id);
        }
        return ids;
    }

    // A camera put back in its format, frame size and rate on destruction.
    class Source
    {
    public:
        Source(std::string const& id)
            : camera_{uvc::Camera::open(id)}
        {
            if (camera_)
            {
                format_ = std::string{pixel_format().get().value_or("")};
                size_ = std::string{frame_size().get().value_or("")};
                rate_ = rate().get().value_or(0.0);
            }
        }

        ~Source()
        {
            if (camera_)
            {
                std::ignore = pixel_format().set(format_);
                std::ignore = frame_size().set(size_);
                std::ignore = rate().set(rate_);
            }
        }

        bool opened() const
        {
            return camera_.has_value();
        }

        uvc::Camera& camera()
        {
            return *camera_;
        }

        NodeMap& map()
        {
            return camera_->features();
        }

        Enumeration& pixel_format()
        {
            return *map().get<Enumeration>("PixelFormat");
        }

        Enumeration& frame_size()
        {
            return *map().get<Enumeration>("FrameSize");
        }

        Float& rate()
        {
            return *map().get<Float>("AcquisitionFrameRate");
        }

        int64_t integer(std::string const& name)
        {
            return map().get<Integer>(name)->get().value_or(-1);
        }

        result<void> execute(std::string const& name)
        {
            return map().get<Command>(name)->execute();
        }

        // The smallest frame size the current format offers, for a quick start.
        void smallest_size()
        {
            for (EnumEntry const* entry : frame_size().entries())
            {
                if (frame_size().set(entry->name()))
                {
                    return;
                }
            }
        }

    private:
        result<uvc::Camera, Error> camera_;
        std::string format_;
        std::string size_;
        double rate_{0.0};
    };

    bool has_entry(Enumeration const& enumeration, std::string const& name)
    {
        for (EnumEntry const* entry : enumeration.entries())
        {
            if (entry->name() == name)
            {
                return true;
            }
        }
        return false;
    }

    // Streams a few frames in the current format and checks what V4L2 reports of them.
    void stream_a_few(Source& source, bool copy)
    {
        auto const payload = static_cast<std::size_t>(source.integer("PayloadSize"));
        ASSERT_GT(payload, 0u);
        auto stream = uvc::v4l2::open_stream(source.camera().device(), copy);
        ASSERT_TRUE(stream) << stream.error().message();
        if (copy)
        {
            EXPECT_TRUE((*stream)->copies());
        }

        std::vector<std::vector<uint8_t>> buffers(4, std::vector<uint8_t>(payload));
        for (auto& buffer : buffers)
        {
            (*stream)->queue(buffer);
        }
        auto started = source.execute("AcquisitionStart");
        ASSERT_TRUE(started) << started.error().message();
        EXPECT_EQ(source.integer("TLParamsLocked"), 1);

        // The OBSBOT Meet SE flags a frame now and then as incomplete, and sends the first frame after a format
        // change in the previous format.
        uint64_t block_id = 0;
        nanoseconds device_timestamp{};
        int complete = 0;
        for (int i = 0; i < 30 and complete < 3; ++i)
        {
            auto frame = wait_ready(**stream, FRAME_TIMEOUT);
            ASSERT_TRUE(frame) << frame.error().message();
            EXPECT_TRUE(frame->status == FrameStatus::complete or frame->status == FrameStatus::missing_packets);
            EXPECT_GT(frame->size, 0u);
            EXPECT_LE(frame->size, payload);
            EXPECT_EQ(frame->width, static_cast<uint32_t>(source.integer("Width")));
            EXPECT_EQ(frame->height, static_cast<uint32_t>(source.integer("Height")));
            EXPECT_GT(frame->block_id, block_id);
            EXPECT_GT(frame->device_timestamp, device_timestamp);
            EXPECT_LT(abs(frame->device_timestamp - frame->host_timestamp.time_since_epoch()), 1s);
            if (frame->status == FrameStatus::complete)
            {
                ++complete;
                if (frame->pixel_format == pfnc::JPEG and i > 0)
                {
                    ASSERT_GE(frame->size, 2u);
                    EXPECT_EQ(frame->buffer[0], 0xFF);
                    EXPECT_EQ(frame->buffer[1], 0xD8);
                }
            }
            block_id = frame->block_id;
            device_timestamp = frame->device_timestamp;
            (*stream)->queue(frame->buffer);
        }
        EXPECT_EQ(complete, 3);

        auto stopped = source.execute("AcquisitionStop");
        EXPECT_TRUE(stopped) << stopped.error().message();
        EXPECT_EQ(source.integer("TLParamsLocked"), 0);
        EXPECT_TRUE((*stream)->close());
    }
}

TEST(UvcStream, EverySourceStreamsInYuyvAndMjpeg)
{
    auto const ids = source_ids();
    if (ids.empty())
    {
        GTEST_SKIP() << "no V4L2 capture node";
    }
    for (std::string const& id : ids)
    {
        Source source{id};
        ASSERT_TRUE(source.opened()) << id;

        std::vector<std::string> formats;
        for (std::string format : {"YUV422_8", "JPEG"})
        {
            if (has_entry(source.pixel_format(), format))
            {
                formats.push_back(format);
            }
        }
        if (formats.empty())
        {
            formats.push_back(std::string{source.pixel_format().get().value_or("")});
        }
        for (std::string const& format : formats)
        {
            SCOPED_TRACE(std::format("{} in {}", id, format));
            ASSERT_TRUE(source.pixel_format().set(format));
            source.smallest_size();
            stream_a_few(source, false);
            if (format == formats.front())
            {
                SCOPED_TRACE("copy");
                stream_a_few(source, true);
            }
        }
    }
}

TEST(UvcStream, WaitTimesOutWhileStopped)
{
    auto const ids = source_ids();
    if (ids.empty())
    {
        GTEST_SKIP() << "no V4L2 capture node";
    }
    Source source{ids.front()};
    ASSERT_TRUE(source.opened());
    auto stream = uvc::Stream::open(source.camera().device());
    ASSERT_TRUE(stream);

    EXPECT_EQ(polled(**stream), -1);
    EXPECT_EQ(readiness(**stream).due, steady_clock::time_point::max());
    auto start = steady_clock::now();
    EXPECT_EQ(error_of((*stream)->wait(0ns)), Errc::timeout);
    EXPECT_LT(steady_clock::now() - start, 1s);

    start = steady_clock::now();
    EXPECT_EQ(error_of((*stream)->wait(30ms)), Errc::timeout);
    EXPECT_GE(steady_clock::now() - start, 30ms);
}

TEST(UvcStream, AcquisitionNeedsAStream)
{
    auto const ids = source_ids();
    if (ids.empty())
    {
        GTEST_SKIP() << "no V4L2 capture node";
    }
    Source source{ids.front()};
    ASSERT_TRUE(source.opened());
    EXPECT_EQ(error_of(source.execute("AcquisitionStart")), Errc::not_available);

    auto stream = uvc::Stream::open(source.camera().device());
    ASSERT_TRUE(stream);
    EXPECT_TRUE((*stream)->close());
    EXPECT_EQ(error_of(source.execute("AcquisitionStart")), Errc::not_available);
}

TEST(UvcStream, FormatIsLockedWhileAcquiringAndAnotherStreamIsDenied)
{
    auto const ids = source_ids();
    if (ids.empty())
    {
        GTEST_SKIP() << "no V4L2 capture node";
    }
    Source source{ids.front()};
    ASSERT_TRUE(source.opened());
    source.smallest_size();
    auto stream = uvc::Stream::open(source.camera().device());
    ASSERT_TRUE(stream);
    std::vector<uint8_t> buffer(static_cast<std::size_t>(source.integer("PayloadSize")));
    (*stream)->queue(buffer);
    ASSERT_TRUE(source.execute("AcquisitionStart"));

    std::string const size{source.frame_size().get().value_or("")};
    EXPECT_EQ(error_of(source.frame_size().set(size)), Errc::locked);

    auto other = uvc::Camera::open(ids.front());
    ASSERT_TRUE(other);
    EXPECT_EQ(error_of(uvc::Stream::open(other->device())), Errc::access_denied);

    ASSERT_TRUE(source.execute("AcquisitionStop"));
    EXPECT_TRUE(source.frame_size().set(size));
}

TEST(UvcStream, BuffersStayQueuedAcrossStopAndStart)
{
    auto const ids = source_ids();
    if (ids.empty())
    {
        GTEST_SKIP() << "no V4L2 capture node";
    }
    Source source{ids.front()};
    ASSERT_TRUE(source.opened());
    source.smallest_size();
    auto stream = uvc::v4l2::open_stream(source.camera().device(), false);
    ASSERT_TRUE(stream);
    auto const payload = static_cast<std::size_t>(source.integer("PayloadSize"));

    // Too small to take a frame without a copy: it comes back first, unused.
    std::vector<uint8_t> small(16);
    std::vector<std::vector<uint8_t>> buffers(2, std::vector<uint8_t>(payload));
    if (not (*stream)->copies())
    {
        (*stream)->queue(small);
    }
    (*stream)->queue(buffers[0]);
    (*stream)->queue(buffers[1]);
    ASSERT_TRUE(source.execute("AcquisitionStart"));
    if (not (*stream)->copies())
    {
        auto rejected = (*stream)->wait(0ns);
        ASSERT_TRUE(rejected);
        EXPECT_EQ(rejected->status, FrameStatus::too_large);
        EXPECT_EQ(rejected->size, 0u);
        EXPECT_EQ(rejected->buffer.data(), small.data());
    }

    auto first = (*stream)->wait(FRAME_TIMEOUT);
    ASSERT_TRUE(first) << first.error().message();
    EXPECT_EQ(first->buffer.data(), buffers[0].data());
    ASSERT_TRUE(source.execute("AcquisitionStop"));

    // buffers[1] was still queued: it takes the first frame of the next run.
    ASSERT_TRUE(source.execute("AcquisitionStart"));
    auto second = (*stream)->wait(FRAME_TIMEOUT);
    ASSERT_TRUE(second) << second.error().message();
    EXPECT_EQ(second->buffer.data(), buffers[1].data());
    // The OBSBOT Meet SE flags a frame now and then as incomplete.
    EXPECT_TRUE(second->status == FrameStatus::complete or second->status == FrameStatus::missing_packets);
    ASSERT_TRUE(source.execute("AcquisitionStop"));
}
