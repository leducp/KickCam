#include <gtest/gtest.h>

#include <vector>

#include "LoadPreview.h"

using namespace kickcam;
using namespace kickcam::ui;

namespace
{
    Kind kind_of(std::string_view feature)
    {
        if (feature == "Width" or feature == "Height")
        {
            return Kind::integer;
        }
        if (feature == "ExposureTime" or feature == "Gain" or feature == "Gamma" or feature.starts_with("KickCam."))
        {
            return Kind::real;
        }
        return Kind::text;
    }
}

TEST(LoadPreview, lists_the_file_values_that_differ_in_file_order)
{
    std::vector<Setting> const now{{"ExposureTime", "11500"}, {"Gain", "0"}, {"ExposureAuto", "Continuous"}, {"Width", "1280"}};
    std::vector<Setting> const file{{"Width", "1280"}, {"ExposureAuto", "Off"}, {"ExposureTime", "7100.5"}, {"Gain", "0.0"},
        {"Gamma", "1"}, {"KickCam.Gains", "1.2 1 1.4"}};
    std::vector<Difference> const found = differences(now, file, kind_of);
    ASSERT_EQ(found.size(), 4u);
    EXPECT_EQ(found[0].feature, "ExposureAuto");
    EXPECT_EQ(found[0].now, "Continuous");
    EXPECT_EQ(found[0].file, "Off");
    EXPECT_EQ(found[1].feature, "ExposureTime");
    EXPECT_EQ(found[2].feature, "Gamma");
    EXPECT_EQ(found[2].now, "not readable now");
    EXPECT_EQ(found[3].feature, "KickCam.Gains");
    EXPECT_EQ(found[3].now, "neutral");
}

TEST(LoadPreview, reals_compare_by_value)
{
    std::vector<Setting> const now{{"ExposureTime", "11500.000001"}, {"Gamma", "1"}};
    std::vector<Setting> const file{{"ExposureTime", "11500"}, {"Gamma", "1.0"}};
    EXPECT_TRUE(differences(now, file, kind_of).empty());
}

TEST(LoadPreview, integers_compare_exactly_and_text_as_written)
{
    std::vector<Setting> const now{{"Width", "1000000"}, {"Height", "1"}, {"DeviceUserID", "1"}};
    std::vector<Setting> const file{{"Width", "1000001"}, {"Height", "001"}, {"DeviceUserID", "001"}};
    std::vector<Difference> const found = differences(now, file, kind_of);
    ASSERT_EQ(found.size(), 2u);
    EXPECT_EQ(found[0].feature, "Width");
    EXPECT_EQ(found[1].feature, "DeviceUserID");
}
