#include <gtest/gtest.h>

#include <format>
#include <optional>
#include <string>
#include <string_view>

#include "kickcam/Requests.h"
#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Camera.h"
#include "FakeDevice.h"
#include "finish.h"

using namespace kickcam;
using namespace kickcam::gev;

namespace
{
    constexpr uint32_t XML_ADDRESS = 0x8000;
    constexpr uint32_t WIDTH_ADDRESS = 0xA000;

    std::string description(int schema_minor)
    {
        return std::format(R"(<?xml version="1.0" encoding="utf-8"?>
<RegisterDescription ModelName="FakeDevice" VendorName="KickCam" StandardNameSpace="GEV"
    SchemaMajorVersion="1" SchemaMinorVersion="{}" SchemaSubMinorVersion="0"
    MajorVersion="1" MinorVersion="0" SubMinorVersion="0"
    ProductGuid="00000000-0000-0000-0000-000000000000" VersionGuid="00000000-0000-0000-0000-000000000000"
    xmlns="http://www.genicam.org/GenApi/Version_1_1">
    <Port Name="Device"/>
    <IntReg Name="Width"><Address>0x{:X}</Address><Length>4</Length><AccessMode>RW</AccessMode><pPort>Device</pPort><Endianess>BigEndian</Endianess></IntReg>
</RegisterDescription>
)", schema_minor, WIDTH_ADDRESS);
    }

    void serve_xml(FakeDevice& fake, std::string_view xml)
    {
        fake.store(XML_ADDRESS, {reinterpret_cast<uint8_t const*>(xml.data()), xml.size()});
        fake.store_text(0x0200, std::format("Local:camera.xml;{:X};{:X}", XML_ADDRESS, xml.size()));
    }

    result<Camera, Error> open(FakeDevice const& fake)
    {
        return tools::open_camera<gev::Device>(fake.endpoint(), ControlOptions{.timeout = 50ms, .retries = 2});
    }
}

namespace
{
    struct WithoutFeatures
    {
        genapi::Port& device();
    };
}

static_assert(not kickcam::camera<WithoutFeatures>);

TEST(Camera, OpensTheDeviceAndItsFeatures)
{
    FakeDevice fake;
    serve_xml(fake, description(1));
    fake.store32(WIDTH_ADDRESS, 1280);
    auto camera = open(fake);
    ASSERT_TRUE(camera) << camera.error().code.message() << ' ' << camera.error().detail;

    auto* width = camera->features().get<genapi::Integer>("Width");
    ASSERT_NE(width, nullptr);
    int const memory_reads = fake.received(gvcp::Command::read_mem);
    EXPECT_EQ(width->get(), 1280);
    EXPECT_EQ(fake.received(gvcp::Command::read_mem), memory_reads + 1);
    EXPECT_TRUE(camera->device().take_control(false));
}

TEST(Camera, FollowsTheSchemaVersionOfTheXml)
{
    FakeDevice fake;
    serve_xml(fake, description(0));
    fake.store32(WIDTH_ADDRESS, 640);
    auto camera = open(fake);
    ASSERT_TRUE(camera) << camera.error().code.message() << ' ' << camera.error().detail;

    int const memory_reads = fake.received(gvcp::Command::read_mem);
    EXPECT_EQ(camera->features().get<genapi::Integer>("Width")->get(), 640);
    EXPECT_EQ(fake.received(gvcp::Command::read_mem), memory_reads); // schema 1.0: READREG
}

TEST(Camera, ReportsAnXmlThatDoesNotParse)
{
    FakeDevice fake;
    std::string xml = description(1);
    std::string_view const port = "<pPort>Device</pPort>";
    xml.erase(xml.find(port), port.size());
    serve_xml(fake, xml);
    auto camera = open(fake);
    ASSERT_FALSE(camera);
    EXPECT_EQ(camera.error().code, Errc::invalid_xml);
    EXPECT_EQ(camera.error().detail, "IntReg 'Width': no <pPort>");
}

TEST(Camera, ReportsADeviceThatDoesNotAnswer)
{
    FakeDevice fake;
    for (int i = 0; i < 3; ++i)
    {
        fake.inject({Fault::drop_command});
    }
    auto camera = open(fake);
    ASSERT_FALSE(camera);
    EXPECT_EQ(camera.error().code, Errc::timeout);
    EXPECT_EQ(camera.error().detail, "");
}

TEST(Camera, ParsesAGivenXmlOnAnOpenDevice)
{
    FakeDevice fake;
    fake.store32(WIDTH_ADDRESS, 640);
    auto device = gev::Device::open(fake.endpoint(), ControlOptions{.timeout = 50ms, .retries = 2});
    ASSERT_TRUE(device);
    auto camera = Camera::parse(std::move(*device), description(0));
    ASSERT_TRUE(camera) << camera.error().code.message() << ' ' << camera.error().detail;

    int const memory_reads = fake.received(gvcp::Command::read_mem);
    EXPECT_EQ(camera->features().get<genapi::Integer>("Width")->get(), 640);
    EXPECT_EQ(fake.received(gvcp::Command::read_mem), memory_reads); // schema 1.0: READREG
}

TEST(Camera, CommandsRetryADeviceThatAnswersBusy)
{
    FakeDevice fake;
    serve_xml(fake, description(1));
    auto opened = open(fake);
    ASSERT_TRUE(opened) << opened.error().code.message() << ' ' << opened.error().detail;
    ASSERT_TRUE(opened->device().take_control(false));

    std::optional<Camera> camera;
    Request width{opened->requests(), *opened->features().get<genapi::Integer>("Width")};
    camera.emplace(std::move(*opened));
    width.retry_after(5ms);
    fake.inject({Fault::status, {}, gvcp::status::BUSY});
    fake.inject({Fault::status, {}, gvcp::status::BUSY});
    auto const start = steady_clock::now();
    width.set<int64_t>(1920, start + 5s);

    camera->requests().step(start);
    EXPECT_EQ(width.status(), RequestStatus::queued);
    EXPECT_EQ(readiness(camera->requests()).due, start + 5ms);
    camera->requests().step(start + 5ms);
    EXPECT_EQ(width.status(), RequestStatus::queued);
    EXPECT_EQ(fake.load32(WIDTH_ADDRESS), 0u);

    camera->requests().step(start + 10ms);
    EXPECT_EQ(width.status(), RequestStatus::done);
    EXPECT_EQ(fake.load32(WIDTH_ADDRESS), 1920u);
    EXPECT_TRUE(camera->requests().empty());
}
