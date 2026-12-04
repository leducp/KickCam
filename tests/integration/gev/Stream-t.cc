#include <gtest/gtest.h>

#include <thread>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Device.h"
#include "kickcam/gev/Network.h"
#include "kickcam/gev/Stream.h"
#include "gev/Bootstrap.h"
#include "FakeDevice.h"

using namespace kickcam;
using namespace kickcam::gev;

namespace
{
    class StreamTest : public testing::Test
    {
    protected:
        void SetUp() override
        {
            auto opened = Device::open(fake.endpoint(), {.timeout = 50ms, .retries = 2});
            ASSERT_TRUE(opened) << opened.error().message();
            device = std::move(*opened);
            ASSERT_TRUE(device->take_control(false));
        }

        uint16_t host_port() const
        {
            return static_cast<uint16_t>(fake.load32(bootstrap::SCP) & 0xFFFF);
        }

        FakeDevice fake;
        std::unique_ptr<Device> device;
    };
}

TEST_F(StreamTest, OpensTheChannelTowardsTheHost)
{
    auto stream = Stream::open(*device, {.packet_size = 1500});
    ASSERT_TRUE(stream) << stream.error().message();
    EXPECT_EQ(fake.load32(bootstrap::SCDA), 0x7F000001u);
    EXPECT_NE(host_port(), 0);
    EXPECT_EQ(fake.load32(bootstrap::SCPS), bootstrap::SCPS_DO_NOT_FRAGMENT | 1500u);
}

TEST_F(StreamTest, KeepsThePacketSizeOfTheDeviceByDefault)
{
    auto stream = Stream::open(*device);
    ASSERT_TRUE(stream);
    EXPECT_EQ(fake.load32(bootstrap::SCPS), 1400u);
}

TEST_F(StreamTest, KnocksOnTheSourcePortForFirewalls)
{
    auto stream = Stream::open(*device);
    ASSERT_TRUE(stream);
    auto const deadline = steady_clock::now() + 1s;
    while (fake.stream_datagrams() == 0 and steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(5ms);
    }
    EXPECT_EQ(fake.stream_datagrams(), 1);
}

TEST_F(StreamTest, ClosesTheChannel)
{
    auto stream = Stream::open(*device);
    ASSERT_TRUE(stream);
    EXPECT_TRUE((*stream)->close());
    EXPECT_EQ(host_port(), 0);

    auto reopened = Stream::open(*device);
    ASSERT_TRUE(reopened);
    EXPECT_NE(host_port(), 0);
    reopened->reset();
    EXPECT_EQ(host_port(), 0);
}

TEST_F(StreamTest, NegotiatesTheLargestPacketSizeThePathCarries)
{
    fake.set_path_mtu(1500);
    auto stream = Stream::open(*device);
    ASSERT_TRUE(stream);
    auto size = (*stream)->negotiate_packet_size(9000);
    ASSERT_TRUE(size) << size.error().message();
    EXPECT_EQ(*size, 1500);
    EXPECT_EQ(fake.load32(bootstrap::SCPS), bootstrap::SCPS_DO_NOT_FRAGMENT | 1500u);
}

TEST_F(StreamTest, NegotiationFailsWhenNoTestPacketArrives)
{
    fake.set_path_mtu(500);
    auto stream = Stream::open(*device);
    ASSERT_TRUE(stream);
    auto size = (*stream)->negotiate_packet_size(1500);
    ASSERT_FALSE(size);
    EXPECT_EQ(size.error(), Errc::timeout);
}

TEST(Network, ReadsTheInterfaceMtu)
{
    auto mtu = interface_mtu(1); // the loopback interface comes first
    ASSERT_TRUE(mtu) << mtu.error().message();
    EXPECT_GE(*mtu, 576u);
    EXPECT_FALSE(interface_mtu(999999));
}
