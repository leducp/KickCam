#include <gtest/gtest.h>

#include <format>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/uvc/Camera.h"
#include "kickcam/uvc/Discovery.h"
#include "common/helpers.h"
#include "finish.h"

using namespace kickcam;
using namespace kickcam::genapi;

namespace
{
    std::vector<uvc::Discovered> sources()
    {
        auto found = uvc::discover();
        EXPECT_TRUE(found) << found.error().message();
        if (not found)
        {
            return {};
        }
        return *found;
    }
}

TEST(UvcCamera, EverySourceReadsEveryFeature)
{
    auto const found = sources();
    if (found.empty())
    {
        GTEST_SKIP() << "no V4L2 capture node";
    }
    for (uvc::Discovered const& source : found)
    {
        SCOPED_TRACE(std::format("{} ({} on {})", source.id, source.source, source.bus));
        EXPECT_FALSE(source.bus.empty());
        EXPECT_FALSE(source.source.empty());
        EXPECT_FALSE(source.info.model.empty());

        auto camera = tools::open_camera<uvc::Device>(source.id);
        ASSERT_TRUE(camera) << camera.error().code.message() << '\n' << camera.error().detail;
        NodeMap const& map = camera->features();
        Reads const reads = read_all(map);
        EXPECT_TRUE(reads.failed.empty()) << testing::PrintToString(reads.failed);
        EXPECT_GT(reads.count, 10);

        auto const* pixel_format = map.get<Enumeration>("PixelFormat");
        ASSERT_NE(pixel_format, nullptr);
        EXPECT_FALSE(pixel_format->entries().empty());
        EXPECT_GT(map.get<Integer>("PayloadSize")->get().value_or(0), 0);
    }
}

TEST(UvcCamera, OpenRejectsWhatIsNotACaptureNode)
{
    EXPECT_EQ(tools::open_camera<uvc::Device>("/dev/null").error().code, Errc::not_available);
    EXPECT_EQ(tools::open_camera<uvc::Device>("/dev/kickcam-no-such-node").error().code, Errc::device_lost);
}
