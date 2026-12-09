#include <gtest/gtest.h>

#include <array>

#include "common/helpers.h"
#include "playerone/VendorRequests.h"
#include "playerone/helpers.h"

using namespace kickcam;
using namespace kickcam::playerone;

TEST(PlayerOneRequests, ControllerBurstsAreLatched)
{
    FakePlayerOne camera;
    VendorRequests requests{camera};
    std::array<uint8_t, 2> const pace{0x23, 0x00};
    ASSERT_TRUE(requests.controller_burst(0x28, pace));
    ASSERT_TRUE(requests.sensor_burst(0x030, pace));
    ASSERT_TRUE(requests.attenuator(0x11));
    Wire expected;
    expected.controller_burst(0x28, {0x23, 0x00}).sensor_burst(0x030, {0x23, 0x00}).attenuator(0x11);
    EXPECT_EQ(camera.requests, expected.requests);
}

TEST(PlayerOneRequests, AFailedBurstStillUnlatches)
{
    FakePlayerOne camera;
    VendorRequests requests{camera};
    camera.fails = [](UsbRequest const& request) { return request.request == 0xC1; };
    std::array<uint8_t, 2> const pace{0x23, 0x00};
    EXPECT_EQ(error_of(requests.controller_burst(0x28, pace)), Errc::device_error);
    EXPECT_EQ(camera.requests.back(), (UsbRequest{0x40, 0xC0, 0, 0x01, {}}));
}

TEST(PlayerOneRequests, ATimeoutIsNotRetried)
{
    FakePlayerOne camera;
    VendorRequests requests{camera};
    camera.failure = make_error_code(Errc::timeout);
    camera.fails = [](UsbRequest const&) { return true; };
    EXPECT_EQ(error_of(requests.sensor(0x3000, 0x01)), Errc::timeout);
    EXPECT_EQ(camera.requests.size(), 1u);
}

TEST(PlayerOneRequests, ReadsComeBackWhole)
{
    FakePlayerOne camera;
    VendorRequests requests{camera};
    std::array<uint8_t, 1> bridge{};
    ASSERT_TRUE(requests.read(BRIDGE_VERSION, bridge));
    EXPECT_EQ(bridge[0], FakePlayerOne::BRIDGE);
}

TEST(PlayerOneRequestsDeathTest, RequestsOffTheListAbort)
{
    FakePlayerOne camera;
    VendorRequests requests{camera};
    std::array<uint8_t, 64> page{};
    EXPECT_DEATH(static_cast<void>(requests.read(0xD1, page)), "");
    EXPECT_DEATH(static_cast<void>(requests.read(0xD0, page)), "");
    EXPECT_DEATH(static_cast<void>(requests.controller(0x25, 0x01)), "");
    std::array<uint8_t, 2> wrong{};
    EXPECT_DEATH(static_cast<void>(requests.read(SERIAL_NUMBER, wrong)), "");
    EXPECT_TRUE(camera.requests.empty());
}
