#include <gtest/gtest.h>

#include <linux/videodev2.h>
#include <unistd.h>

#include <array>
#include <tuple>

#include "kickcam/realsense/Stream.h"
#include "realsense/Source.h"
#include "uvc/helpers.h"
#include "uvc/v4l2/FakeDriver.h"
#include "FakeMonitor.h"
#include "FakeXu.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::realsense;

TEST(RealSenseStream, DestroyingAClosedStreamKeepsTheStartCallbackOfItsReplacement)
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
    int starts = 0;
    source.on_start([&] { ++starts; });
    first->reset();

    std::array<uint8_t, 4> const one{1, 0, 0, 0};
    std::ignore = source.write(source.node().registers().address("AcquisitionStart"), one);
    EXPECT_EQ(starts, 1);
    uvc::v4l2::fake_driver = nullptr;
}

TEST(RealSenseStream, ReportsTheCaptureModeOfItsVideoNode)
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
    EXPECT_EQ((*stream)->capture_mode(), CaptureMode::copy);
    stream->reset();
    uvc::v4l2::fake_driver = nullptr;
}
