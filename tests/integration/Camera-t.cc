#include <gtest/gtest.h>

#include <array>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "common/CameraHelpers.h"
#include "common/helpers.h"
#include "finish.h"
#include "gev/Bootstrap.h"
#include "gev/Register32.h"
#include "integration/gev/FakeDevice.h"
#include "kickcam/Readiness.h"
#include "kickcam/Requests.h"
#include "kickcam/camera.h"

using namespace kickcam;
using namespace kickcam::gev;

namespace
{
    constexpr uint32_t XML_ADDRESS = 0x8000;
    constexpr uint32_t LOCKED = 0xA000;
    constexpr uint32_t START = 0xA004;
    constexpr uint32_t STOP = 0xA008;
    constexpr uint32_t PAYLOAD_SIZE = 0xA00C;
    constexpr std::size_t PAYLOAD = 5000;

    // A guarded lock reads its availability from an address the device rejects.
    std::string description(bool guarded_lock = false)
    {
        std::string xml = R"(<?xml version="1.0" encoding="utf-8"?>
<RegisterDescription ModelName="FakeDevice" VendorName="KickCam" StandardNameSpace="GEV"
    SchemaMajorVersion="1" SchemaMinorVersion="1" SchemaSubMinorVersion="0"
    MajorVersion="1" MinorVersion="0" SubMinorVersion="0"
    ProductGuid="00000000-0000-0000-0000-000000000000" VersionGuid="00000000-0000-0000-0000-000000000000"
    xmlns="http://www.genicam.org/GenApi/Version_1_1">
    <Port Name="Device"/>
    <Command Name="AcquisitionStart"><pValue>AcquisitionStartReg</pValue><CommandValue>1</CommandValue></Command>
    <Command Name="AcquisitionStop"><pValue>AcquisitionStopReg</pValue><CommandValue>1</CommandValue></Command>
)";
        constexpr std::array<std::pair<char const*, uint32_t>, 4> registers{{
            {"TLParamsLocked", LOCKED}, {"AcquisitionStartReg", START}, {"AcquisitionStopReg", STOP}, {"PayloadSize", PAYLOAD_SIZE},
        }};
        for (auto const& [name, address] : registers)
        {
            std::string_view condition;
            if (guarded_lock and address == LOCKED)
            {
                condition = "<pIsAvailable>LockAvailable</pIsAvailable>";
            }
            xml += std::format("    <IntReg Name=\"{}\">{}<Address>0x{:X}</Address><Length>4</Length><AccessMode>RW</AccessMode>"
                               "<pPort>Device</pPort><Endianess>BigEndian</Endianess></IntReg>\n",
                               name, condition, address);
        }
        if (guarded_lock)
        {
            xml += "    <IntReg Name=\"LockAvailable\"><Address>0x20000</Address><Length>4</Length><AccessMode>RO</AccessMode>"
                   "<pPort>Device</pPort><Endianess>BigEndian</Endianess></IntReg>\n";
        }
        xml += "</RegisterDescription>\n";
        return xml;
    }

    class AnyCameraGev : public testing::Test
    {
    protected:
        void SetUp() override
        {
            serve(description());
            fake.store32(PAYLOAD_SIZE, PAYLOAD);
            camera = open();
            ASSERT_NE(camera, nullptr);
        }

        void serve(std::string const& xml)
        {
            fake.store(XML_ADDRESS, {reinterpret_cast<uint8_t const*>(xml.data()), xml.size()});
            fake.store_text(0x0200, std::format("Local:camera.xml;{:X};{:X}", XML_ADDRESS, xml.size()));
        }

        std::unique_ptr<AnyCamera> open()
        {
            CameraOptions options;
            options.gev_control = LOOPBACK_CONTROL;
            auto device = gev::Device::open(fake.endpoint(), options.gev_control);
            EXPECT_TRUE(device) << device.error().message();
            if (not device)
            {
                return nullptr;
            }
            auto opened = tools::finish(*AnyCamera::open(std::move(*device), options));
            EXPECT_TRUE(opened) << opened.error().code.message() << ' ' << opened.error().detail;
            if (not opened)
            {
                return nullptr;
            }
            return std::move(*opened);
        }

        bool controlled() const
        {
            return (fake.load32(bootstrap::CCP) & bootstrap::CCP_CONTROL) != 0;
        }

        FakeDevice fake;
        std::unique_ptr<AnyCamera> camera;
        std::vector<uint8_t> buffer = std::vector<uint8_t>(PAYLOAD);
        std::array<std::span<uint8_t>, 1> buffers{buffer};
    };
}

TEST_F(AnyCameraGev, OpenTakesControlAndDestructionReleasesIt)
{
    EXPECT_TRUE(controlled());
    camera.reset();
    EXPECT_FALSE(controlled());
}

TEST_F(AnyCameraGev, OpensBySpecOnTheDevicePort)
{
    camera.reset();
    Endpoint const endpoint = fake.endpoint();
    ASSERT_NE(endpoint.port, GVCP_PORT);
    std::string const spec = std::format("gev:{}:{}", to_string(endpoint.address), endpoint.port);
    auto opening = AnyCamera::open(spec, {.gev_control = LOOPBACK_CONTROL});
    ASSERT_TRUE(opening) << opening.error().message();
    auto opened = tools::finish(**opening);
    ASSERT_TRUE(opened) << opened.error().message();
    EXPECT_TRUE(controlled());
}

TEST_F(AnyCameraGev, AnotherControllerFailsTheOpen)
{
    auto device = gev::Device::open(fake.endpoint(), LOOPBACK_CONTROL);
    ASSERT_TRUE(device);
    auto opened = tools::finish(*AnyCamera::open(std::move(*device)));
    ASSERT_FALSE(opened);
    EXPECT_EQ(opened.error().code, Errc::access_denied);
}

TEST_F(AnyCameraGev, ABusyDeviceDelaysTakingControl)
{
    camera.reset();
    auto device = gev::Device::open(fake.endpoint(), LOOPBACK_CONTROL);
    ASSERT_TRUE(device);
    auto opening = AnyCamera::open(std::move(*device));
    // The URL, then the XML in 512-byte chunks.
    int const reads = fake.received(gvcp::Command::read_mem) + 1 + static_cast<int>((description().size() + 511) / 512);
    while (fake.received(gvcp::Command::read_mem) < reads)
    {
        ASSERT_EQ(error_of(opening->step()), Errc::again);
    }
    fake.inject({Fault::status, {}, gvcp::status::BUSY});
    EXPECT_EQ(error_of(opening->step()), Errc::again);
    EXPECT_FALSE(controlled());

    auto opened = tools::finish(*opening);
    ASSERT_TRUE(opened) << opened.error().message();
    EXPECT_TRUE(controlled());
}

TEST_F(AnyCameraGev, ThePacketProbeIsDueOnceTheStreamOpens)
{
    fake.set_path_mtu(1500);
    camera->start(buffers);
    auto started = tools::until_done([&]
    {
        auto step = camera->step();
        if (not step)
        {
            EXPECT_LT(readiness(*camera).due, steady_clock::now() + 100ms);
        }
        return step;
    }, *camera);
    ASSERT_TRUE(started) << started.error().message();
}

TEST_F(AnyCameraGev, AQueuedRequestDoesNotSpinThePacketProbe)
{
    fake.set_path_mtu(1500);
    Request payload{camera->requests(), *camera->features().get<genapi::Integer>("PayloadSize")};
    payload.get(steady_clock::now() + 5s);
    camera->start(buffers);
    int steps = 0;
    std::array<bool, 1> ready{};
    auto const deadline = steady_clock::now() + 5s;
    result<void> started = make_unexpected(Errc::again);
    while (error_of(started) == Errc::again and steady_clock::now() < deadline)
    {
        std::array const set{readiness(*camera)};
        ASSERT_TRUE(wait_any(set, ready, deadline));
        started = camera->step();
        ++steps;
    }
    ASSERT_TRUE(started) << started.error().message();
    EXPECT_LT(steps, 200);
}

TEST_F(AnyCameraGev, StoppingDuringThePacketProbeRestoresThePacketSize)
{
    fake.set_path_mtu(1500);
    camera->start(buffers);
    for (int i = 0; i < 20 and (fake.load32(bootstrap::SCPS) & bootstrap::SCPS_DO_NOT_FRAGMENT) == 0; ++i)
    {
        ASSERT_EQ(error_of(camera->step()), Errc::again);
    }
    ASSERT_NE(fake.load32(bootstrap::SCPS) & bootstrap::SCPS_DO_NOT_FRAGMENT, 0u);
    ASSERT_TRUE(stop_camera(*camera));
    EXPECT_EQ(fake.load32(bootstrap::SCPS), 1400u);
    EXPECT_EQ(fake.load32(bootstrap::SCP), 0u);
}

TEST_F(AnyCameraGev, AFailedLockAccessFailsTheStart)
{
    camera.reset();
    serve(description(true));
    camera = open();
    ASSERT_NE(camera, nullptr);
    auto started = start_camera(*camera, buffers);
    EXPECT_EQ(error_of(started), Errc::invalid_address);
    EXPECT_EQ(fake.load32(START), 0u);
    EXPECT_EQ(camera->stream(), nullptr);
}

TEST_F(AnyCameraGev, StartNegotiatesLocksAndAcquires)
{
    fake.set_path_mtu(1500);
    ASSERT_TRUE(start_camera(*camera, buffers));
    EXPECT_EQ(fake.load32(bootstrap::SCPS) & 0xFFFF, 1500u);
    EXPECT_EQ(fake.load32(LOCKED), 1u);
    EXPECT_EQ(fake.load32(START), 1u);

    FrameSpec spec{.block_id = 3, .payload = std::vector<uint8_t>(PAYLOAD, 0x5A), .width = 100, .height = 50};
    fake.send_frame(spec);
    std::array<bool, 1> ready{};
    auto const deadline = steady_clock::now() + 1s;
    result<Frame> frame = make_unexpected(Errc::timeout);
    while (not frame and steady_clock::now() < deadline)
    {
        std::array const set{readiness(*camera)};
        ASSERT_TRUE(wait_any(set, ready, deadline));
        ASSERT_TRUE(camera->step());
        frame = camera->stream()->wait(0ns);
    }
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->status, FrameStatus::complete);
    EXPECT_EQ(frame->block_id, 3u);
    EXPECT_EQ(frame->buffer.data(), buffer.data());

    ASSERT_TRUE(stop_camera(*camera));
    EXPECT_EQ(fake.load32(STOP), 1u);
    EXPECT_EQ(fake.load32(LOCKED), 0u);
    EXPECT_EQ(fake.load32(bootstrap::SCP), 0u);
    EXPECT_TRUE(controlled());
}

TEST_F(AnyCameraGev, ReadinessIsDueForTheHeartbeat)
{
    ASSERT_TRUE(write32(camera->device(), bootstrap::HEARTBEAT_TIMEOUT, 600));
    auto const due = readiness(*camera).due;
    EXPECT_LT(due, steady_clock::now() + 250ms);
    int const reads = fake.received(gvcp::Command::read_reg);
    std::this_thread::sleep_until(due);
    ASSERT_TRUE(camera->step());
    EXPECT_GT(fake.received(gvcp::Command::read_reg), reads);
    EXPECT_GT(readiness(*camera).due, due);
}

TEST_F(AnyCameraGev, AnAbandonedCameraLeavesTheDeviceAlone)
{
    ASSERT_TRUE(start_camera(*camera, buffers));
    camera->abandon();
    int const writes = fake.received(gvcp::Command::write_reg) + fake.received(gvcp::Command::write_mem);
    camera.reset();
    EXPECT_EQ(fake.received(gvcp::Command::write_reg) + fake.received(gvcp::Command::write_mem), writes);
    EXPECT_EQ(fake.load32(LOCKED), 1u);
}

TEST(AnyCameraSpec, ResolvesAGigEIdentifierThroughDiscovery)
{
    auto opened = AnyCamera::open("gev:kickcam-no-such-camera", {.gev_discovery = 100ms});
    ASSERT_FALSE(opened);
    EXPECT_EQ(opened.error(), Errc::device_lost);
    EXPECT_TRUE(opened.error().detail.starts_with("no camera matches gev:kickcam-no-such-camera")) << opened.error().detail;
}
