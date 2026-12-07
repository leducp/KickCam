#include <gtest/gtest.h>

#include <linux/videodev2.h>

#include <cstdint>
#include <initializer_list>

#include "realsense/Role.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::realsense;

namespace
{
    uvc::Model offering(std::initializer_list<uint32_t> fourccs)
    {
        uvc::Model model;
        for (uint32_t fourcc : fourccs)
        {
            model.formats.push_back({0, fourcc, {}});
        }
        return model;
    }
}

TEST(RealSenseRole, D455SourcesAreToldApartByTheirFormats)
{
    EXPECT_EQ(role_of(offering({V4L2_PIX_FMT_Z16})), Role::depth);
    EXPECT_EQ(role_of(offering({V4L2_PIX_FMT_GREY, V4L2_PIX_FMT_UYVY, V4L2_PIX_FMT_Y8I, V4L2_PIX_FMT_Y12I})), Role::infrared);
    EXPECT_EQ(role_of(offering({V4L2_PIX_FMT_YUYV})), Role::color);
}

TEST(RealSenseRole, EachInfraredFormatDecidesAlone)
{
    for (uint32_t fourcc : {V4L2_PIX_FMT_GREY, V4L2_PIX_FMT_Y8I, V4L2_PIX_FMT_Y12I})
    {
        EXPECT_EQ(role_of(offering({fourcc})), Role::infrared);
    }
}

TEST(RealSenseRole, UndecidedSourcesAreRefused)
{
    EXPECT_EQ(error_of(role_of(offering({}))), Errc::not_available);
    EXPECT_EQ(error_of(role_of(offering({V4L2_PIX_FMT_UYVY}))), Errc::not_available);
    EXPECT_EQ(error_of(role_of(offering({V4L2_PIX_FMT_MJPEG}))), Errc::not_available);
}
