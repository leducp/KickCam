#include <gtest/gtest.h>

#include <array>

#include "common/helpers.h"
#include "touptek/VendorRequests.h"
#include "touptek/helpers.h"

using namespace kickcam;
using namespace kickcam::touptek;

TEST(TouptekRequests, RegistersGoInClearUnderKeyZero)
{
    FakeTouptek camera;
    VendorRequests requests{camera, ALTAIR_178C3};
    ASSERT_TRUE(requests.announce_key());
    ASSERT_TRUE(requests.sensor(0x3015, 0x50));
    ASSERT_TRUE(requests.controller(0xA200, 304));
    auto identity = requests.read(IDENTITY);
    ASSERT_TRUE(identity);
    ASSERT_TRUE(requests.run_state(RunState::streaming));
    Wire expected;
    expected.key().sensor(0x3015, 0x50).controller(0xA200, 304).read(0xffff).run_state(3);
    EXPECT_EQ(camera.requests, expected.requests);
    EXPECT_EQ(camera.sensor(0x3015), 0x50);
    EXPECT_EQ(camera.controller(0xA200), 304);
}

TEST(TouptekRequests, AWriteMustAnswerItsStatusByte)
{
    FakeTouptek camera;
    VendorRequests requests{camera, ALTAIR_178C3};
    ASSERT_TRUE(requests.announce_key());
    camera.written = 0x07;
    EXPECT_EQ(error_of(requests.sensor(0x3007, 1)), Errc::protocol_error);
    EXPECT_EQ(error_of(requests.controller(0x0A00, 0)), Errc::protocol_error);
}

TEST(TouptekRequests, ReadsComeBackWhole)
{
    FakeTouptek camera;
    VendorRequests requests{camera, ALTAIR_178C3};
    auto firmware = requests.text(Text::firmware);
    ASSERT_TRUE(firmware);
    EXPECT_EQ(*firmware, "1.5.0.20180706");
    auto hardware = requests.text(Text::hardware);
    ASSERT_TRUE(hardware);
    EXPECT_EQ(*hardware, "2.0");
    auto temperature = requests.temperature();
    ASSERT_TRUE(temperature);
    EXPECT_EQ(*temperature, 0x16a0);
    std::array<uint8_t, 4> field{};
    ASSERT_TRUE(requests.eeprom(0, field));
    EXPECT_EQ(field, (std::array<uint8_t, 4>{0xad, 0x1c, 0, 0}));
}

TEST(TouptekRequestsDeathTest, RequestsOffTheListAbort)
{
    FakeTouptek camera;
    VendorRequests requests{camera, ALTAIR_178C3};
    EXPECT_DEATH(static_cast<void>(requests.sensor(0x3015, 1)), ""); // before the key
    ASSERT_TRUE(requests.announce_key());
    camera.requests.clear();
    EXPECT_DEATH(static_cast<void>(requests.sensor(0x3017, 1)), "");
    EXPECT_DEATH(static_cast<void>(requests.sensor(0x0200, 1)), "");
    EXPECT_DEATH(static_cast<void>(requests.controller(0x1C00, 1)), "");
    EXPECT_DEATH(static_cast<void>(requests.controller(0x0300, 1)), "");
    EXPECT_DEATH(static_cast<void>(requests.read(0x3000)), "");
    std::array<uint8_t, 64> page{};
    EXPECT_DEATH(static_cast<void>(requests.eeprom(8160, page)), "");
    std::array<uint8_t, 2> tiny{};
    EXPECT_DEATH(static_cast<void>(requests.eeprom(0, tiny)), "");
    std::array<uint8_t, 4097> large{};
    EXPECT_DEATH(static_cast<void>(requests.eeprom(0, large)), "");
    EXPECT_TRUE(camera.requests.empty());
}
