#include <gtest/gtest.h>

#include <format>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Device.h"
#include "gev/Bootstrap.h"
#include "FakeDevice.h"
#include "ZipWriter.h"
#include "common/helpers.h"
#include "finish.h"

using namespace kickcam;
using namespace kickcam::gev;

namespace
{
    std::string const XML = "<?xml version=\"1.0\"?>\n<RegisterDescription ModelName=\"FakeDevice\"/>\n";

    class XmlTest : public testing::Test
    {
    protected:
        void SetUp() override
        {
            archive = zip("device.xml", XML);
            fake.store(0x8000, archive);
            auto opened = gev::Device::open(fake.endpoint(), LOOPBACK_CONTROL);
            ASSERT_TRUE(opened) << opened.error().message();
            device = std::move(*opened);
        }

        std::string url() const
        {
            return std::format("Local:device.zip;8000;{:X}", archive.size());
        }

        FakeDevice fake;
        std::vector<uint8_t> archive;
        std::unique_ptr<gev::Device> device;
    };
}

TEST_F(XmlTest, ReadsTheZippedXmlOfTheFirstUrl)
{
    fake.store_text(bootstrap::FIRST_URL, url());
    EXPECT_EQ(tools::until_done([&] { return device->xml(); }), XML);
}

TEST_F(XmlTest, FallsBackToTheSecondUrl)
{
    // The ChinaVision GE134GC stores a bare filename in its second URL register.
    fake.store_text(bootstrap::FIRST_URL, "GE_C_240724.zip");
    fake.store_text(bootstrap::SECOND_URL, url());
    EXPECT_EQ(tools::until_done([&] { return device->xml(); }), XML);
}

TEST_F(XmlTest, FailsWithTheErrorOfTheFirstUrl)
{
    fake.store_text(bootstrap::FIRST_URL, "Local:device.zip;20000;10");
    fake.store_text(bootstrap::SECOND_URL, "GE_C_240724.zip");
    auto xml = tools::until_done([&] { return device->xml(); });
    ASSERT_FALSE(xml);
    EXPECT_EQ(xml.error(), Errc::invalid_address);
}
