#include <gtest/gtest.h>

#include <linux/videodev2.h>
#include <unistd.h>

#include <array>
#include <thread>
#include <tuple>
#include <vector>

#include "kickcam/realsense/Stream.h"
#include "realsense/Source.h"
#include "uvc/helpers.h"
#include "uvc/v4l2/FakeDriver.h"
#include "FakeMonitor.h"
#include "FakeXu.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::realsense;

TEST(RealSenseStream, DestroyingAClosedStreamKeepsItsReplacementAttached)
{
    uvc::v4l2::FakeDriver fake;
    uvc::v4l2::fake_driver = &fake;
    FakeXu xu = d455();
    FakeMonitor monitor;
    TemporaryFile lock;
    uvc::Model model = uvc::d455_depth();
    std::vector<uint32_t> ids(model.controls.size(), V4L2_CID_GAIN);
    Source source{uvc::v4l2::Queried{fake.fd, std::move(model), std::move(ids)}, xu.query(), monitor.query(), ::dup(lock.fd()),
                  Role::depth};
    ASSERT_TRUE(source.finish());

    auto first = realsense::Stream::open(source);
    ASSERT_TRUE(first) << first.error().message();
    ASSERT_TRUE((*first)->close());
    auto second = realsense::Stream::open(source);
    ASSERT_TRUE(second) << second.error().message();
    first->reset();

    std::array<uint8_t, 4> const one{1, 0, 0, 0};
    EXPECT_TRUE(source.write(source.node().registers().address("AcquisitionStart"), one));
    EXPECT_TRUE(fake.streaming);
    second->reset();
    uvc::v4l2::fake_driver = nullptr;
}

TEST(RealSenseStream, ReportsTheStatusOfItsVideoNode)
{
    uvc::v4l2::FakeDriver fake;
    uvc::v4l2::fake_driver = &fake;
    fake.userptr = false;
    FakeXu xu = d455();
    FakeMonitor monitor;
    TemporaryFile lock;
    uvc::Model model = uvc::d455_depth();
    std::vector<uint32_t> ids(model.controls.size(), V4L2_CID_GAIN);
    Source source{uvc::v4l2::Queried{fake.fd, std::move(model), std::move(ids)}, xu.query(), monitor.query(), ::dup(lock.fd()),
                  Role::depth};
    ASSERT_TRUE(source.finish());

    auto stream = realsense::Stream::open(source);
    ASSERT_TRUE(stream) << stream.error().message();
    std::array<uint8_t, 4> const one{1, 0, 0, 0};
    ASSERT_TRUE(source.write(source.node().registers().address("AcquisitionStart"), one));
    fake.capture();
    std::this_thread::sleep_for(1ms);
    std::vector<uint8_t> buffer(uvc::v4l2::FAKE_SIZE);
    (*stream)->queue(buffer);
    EXPECT_EQ(error_of((*stream)->wait(0ns)), Errc::timeout);
    fake.capture();
    ASSERT_TRUE((*stream)->wait(0ns));

    StreamStatus const status = (*stream)->status();
    EXPECT_EQ(status.capture_mode, CaptureMode::copy);
    EXPECT_EQ(status.frames_complete, 1u);
    EXPECT_EQ(status.frames_incomplete, 0u);
    EXPECT_EQ(status.frames_dropped, 1u);
    stream->reset();
    uvc::v4l2::fake_driver = nullptr;
}
