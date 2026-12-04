#include <gtest/gtest.h>

#include <format>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/uvc/Camera.h"
#include "kickcam/uvc/Discovery.h"

using namespace kickcam;
using namespace kickcam::genapi;

namespace
{
    // Reads every readable feature under the category; returns the names of those that fail.
    void read_all(NodeMap const& map, Category const& category, std::vector<std::string>& failed, int& read)
    {
        for (Node* feature : category.features())
        {
            auto const* sub = map.get<Category>(feature->name());
            if (sub != nullptr)
            {
                read_all(map, *sub, failed, read);
                continue;
            }
            auto access = feature->access();
            if (not access)
            {
                failed.push_back(feature->name());
                continue;
            }
            if (*access != Access::RO and *access != Access::RW)
            {
                continue;
            }
            std::error_code error;
            if (auto const* integer = map.get<Integer>(feature->name()); integer != nullptr)
            {
                error = integer->get().error_or({});
            }
            else if (auto const* real = map.get<Float>(feature->name()); real != nullptr)
            {
                error = real->get().error_or({});
            }
            else if (auto const* boolean = map.get<Boolean>(feature->name()); boolean != nullptr)
            {
                error = boolean->get().error_or({});
            }
            else if (auto const* enumeration = map.get<Enumeration>(feature->name()); enumeration != nullptr)
            {
                error = enumeration->get().error_or({});
            }
            else if (auto const* text = map.get<String>(feature->name()); text != nullptr)
            {
                error = text->get().error_or({});
            }
            ++read;
            if (error)
            {
                failed.push_back(std::format("{}: {}", feature->name(), error.message()));
            }
        }
    }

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

        auto camera = uvc::Camera::open(source.id);
        ASSERT_TRUE(camera) << camera.error().code.message() << '\n' << camera.error().detail;
        NodeMap const& map = camera->features();
        auto const* root = map.get<Category>("Root");
        ASSERT_NE(root, nullptr);

        std::vector<std::string> failed;
        int read = 0;
        read_all(map, *root, failed, read);
        EXPECT_TRUE(failed.empty()) << testing::PrintToString(failed);
        EXPECT_GT(read, 10);

        auto const* pixel_format = map.get<Enumeration>("PixelFormat");
        ASSERT_NE(pixel_format, nullptr);
        EXPECT_FALSE(pixel_format->entries().empty());
        EXPECT_GT(map.get<Integer>("PayloadSize")->get().value_or(0), 0);
    }
}

TEST(UvcCamera, OpenRejectsWhatIsNotACaptureNode)
{
    EXPECT_EQ(uvc::Camera::open("/dev/null").error().code, Errc::not_available);
    EXPECT_EQ(uvc::Camera::open("/dev/kickcam-no-such-node").error().code, Errc::device_lost);
}
