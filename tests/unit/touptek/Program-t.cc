#include <gtest/gtest.h>

#include <utility>
#include <vector>

#include "common/helpers.h"
#include "kickcam/PixelFormat.h"
#include "touptek/Program.h"
#include "touptek/helpers.h"

using namespace kickcam;
using namespace kickcam::touptek;

namespace
{
    // Steps 1-4 of a start.
    Wire& opening(Wire& wire)
    {
        wire.begin_start().sensor(0x3009, 1);
        for (SensorWrite const& write : ALTAIR_178C3.init)
        {
            wire.sensor(write.reg, write.value);
        }
        return wire.sensor(0x3007, 1).sensor(0x3004, 0).sensor(0x3059, 2).sensor(0x3066, 6).sensor(0x301b, 0x1e).sensor(0x3015, 0)
               .sensor(0x3016, 0).sensor(0x3018, 0);
    }

    Wire& exposure(Wire& wire, uint32_t shutter, uint32_t frame_length)
    {
        return wire.sensor(0x3007, 1).sensor(0x3034, static_cast<uint8_t>(shutter)).sensor(0x3035, static_cast<uint8_t>(shutter >> 8))
               .sensor(0x3036, static_cast<uint8_t>(shutter >> 16)).sensor(0x3007, 0)
               .controller(0x4000, static_cast<uint16_t>(frame_length >> 16)).controller(0x5000, static_cast<uint16_t>(frame_length));
    }

    class TouptekProgram : public testing::Test
    {
    protected:
        void SetUp() override
        {
            ASSERT_TRUE(requests.announce_key());
            camera.requests.clear();
        }

        result<void> steps(Step first, Step last)
        {
            for (auto step = std::to_underlying(first); step <= std::to_underlying(last); ++step)
            {
                auto done = write_step(requests, ALTAIR_178C3, settings, static_cast<Step>(step));
                if (not done)
                {
                    return done;
                }
            }
            return {};
        }

        FakeTouptek camera;
        VendorRequests requests{camera, ALTAIR_178C3};
        Settings settings = defaults(ALTAIR_178C3);
    };
}

TEST_F(TouptekProgram, WakeAnnouncesTheKeyAndResetsTheController)
{
    FakeTouptek fresh;
    VendorRequests woken{fresh, ALTAIR_178C3};
    ASSERT_TRUE(wake(woken));
    Wire expected;
    expected.key().run_state(1).run_state(0).run_state(1).read(0xffff);
    EXPECT_EQ(fresh.requests, expected.requests);
}

TEST_F(TouptekProgram, TheSerialNumberIsReadInAlignedPieces)
{
    auto serial = read_serial(requests);
    ASSERT_TRUE(serial);
    EXPECT_EQ(*serial, "AA220823131143178C3E2ABF50A30D9");
    Wire expected;
    expected.eeprom(0, 4).eeprom(4096, 7341 + 32 - 4096);
    EXPECT_EQ(camera.requests, expected.requests);

    camera.requests.clear();
    camera.serial_offset = 4090;
    serial = read_serial(requests);
    ASSERT_TRUE(serial);
    EXPECT_EQ(*serial, "AA220823131143178C3E2ABF50A30D9");
    expected.requests.clear();
    expected.eeprom(0, 4).eeprom(0, 4096).eeprom(4096, 26);
    EXPECT_EQ(camera.requests, expected.requests);

    camera.serial_offset = 8150;
    EXPECT_EQ(error_of(read_serial(requests)), Errc::protocol_error);
}

TEST_F(TouptekProgram, AStartAtFullResolutionFollowsTheSequence)
{
    ASSERT_TRUE(steps(Step::begin, Step::run));
    Wire expected;
    opening(expected)
    .controller(0x0200, 0).sensor(0x300d, 0).sensor(0x3059, 0).sensor(0x300e, 0).sensor(0x300f, 0).sensor(0x3010, 0).sensor(0x3101, 0x30)
    .sensor(0x31a5, 1).sensor(0x31a4, 1).sensor16(0x319c, 10).sensor16(0x31a0, 0).sensor16(0x319e, 3072).sensor16(0x31a2, 2064)
    .controller(0xA200, 304).controller(0xA400, 2048).controller(0xA600, 2).controller(0xA800, 0x15)
    .controller(0x8000, 214);
    exposure(expected, 846, 2108).sensor(0x3007, 0).sensor(0x3000, 0).controller(0x0A00, 0);
    exposure(expected, 846, 2108)
    .sensor(0x3007, 1).sensor16(0x301f, 0).sensor(0x3007, 0)
    .sensor(0x3007, 1).sensor16(0x3015, 0).sensor(0x3007, 0)
    .run_state(3);
    EXPECT_EQ(camera.requests, expected.requests);
}

TEST_F(TouptekProgram, ABinnedStartCropsInTheController)
{
    settings.pixel_format = pfnc::BayerRG16;
    settings.binning = 2;
    settings.width = 400;
    settings.height = 40;
    settings.offset_x = 240;
    settings.offset_y = 400;
    settings.exposure = 1'000'000;
    settings.gain = 340;
    settings.black_level = 320;
    ASSERT_TRUE(steps(Step::begin, Step::settings));
    Wire expected;
    opening(expected)
    .controller(0x0200, 1).sensor(0x300e, 0x23).sensor(0x300f, 0).sensor(0x3010, 1).sensor(0x300d, 5).sensor(0x3059, 2).sensor(0x3101, 0x30)
    .controller(0xA200, 40).controller(0xA400, 40).controller(0xA600, 2 + 24).controller(0xA800, 15 + 400)
    .controller(0x8000, 210);
    // 1 s at 210 clocks a line: 128571 lines.
    exposure(expected, 8, 128'579).sensor(0x3007, 0).sensor(0x3000, 0).controller(0x0A00, 0);
    exposure(expected, 8, 128'579)
    .sensor(0x3007, 1).sensor16(0x301f, 340).sensor(0x3007, 0)
    .sensor(0x3007, 1).sensor16(0x3015, 320).sensor(0x3007, 0);
    EXPECT_EQ(camera.requests, expected.requests);
}

TEST_F(TouptekProgram, FullResolutionWindowsGoToTheSensor)
{
    settings.width = 80;
    settings.height = 2;
    settings.offset_x = 520;
    settings.offset_y = 800;
    ASSERT_TRUE(steps(Step::begin, Step::settings));
    EXPECT_EQ(camera.sensor(0x319c) | camera.sensor(0x319d) << 8, 530);
    EXPECT_EQ(camera.sensor(0x31a0) | camera.sensor(0x31a1) << 8, 800);
    EXPECT_EQ(camera.sensor(0x319e) | camera.sensor(0x319f) << 8, 112);
    EXPECT_EQ(camera.sensor(0x31a2) | camera.sensor(0x31a3) << 8, 18);
    EXPECT_EQ(camera.controller(0xA200), 8);
    EXPECT_EQ(camera.controller(0xA400), 2);
    EXPECT_EQ(camera.controller(0xA600), 2);
    EXPECT_EQ(camera.controller(0xA800), 0x15);
}

TEST_F(TouptekProgram, TriggerAndStop)
{
    ASSERT_TRUE(trigger(requests, CONTINUOUS));
    ASSERT_TRUE(steps(Step::halt, Step::stop));
    Wire expected;
    expected.controller(0x0A00, 0).controller(0x0A00, 0xffff)
    .controller(0x0A00, 0).controller(0x0A00, 0).sensor(0x3009, 1).run_state(0).end_stop();
    EXPECT_EQ(camera.requests, expected.requests);
}

TEST_F(TouptekProgram, LiveBlocksAreHeld)
{
    settings.exposure = 20'000;
    settings.gain = 60;
    settings.black_level = 1280;
    ASSERT_TRUE(write_exposure(requests, ALTAIR_178C3, settings));
    ASSERT_TRUE(write_gain(requests, settings.gain));
    ASSERT_TRUE(write_black_level(requests, ALTAIR_178C3, settings));
    Wire expected;
    exposure(expected, 8, 2531).sensor(0x3007, 1).sensor16(0x301f, 60).sensor(0x3007, 0).sensor(0x3007, 1).sensor16(0x3015, 80).sensor(0x3007, 0);
    EXPECT_EQ(camera.requests, expected.requests);
}

TEST_F(TouptekProgram, AFailedRequestStopsTheSequence)
{
    camera.fails = [](UsbRequest const& request) { return request.request == 0x26 and request.index == 0x3009; };
    EXPECT_EQ(error_of(write_step(requests, ALTAIR_178C3, settings, Step::arm)), Errc::device_error);
    EXPECT_EQ(camera.requests.size(), 1u);
    camera.fails = [](UsbRequest const& request) { return request.request == 0x26 and request.index == 0x3007; };
    camera.requests.clear();
    EXPECT_EQ(error_of(write_step(requests, ALTAIR_178C3, settings, Step::settings)), Errc::device_error);
    EXPECT_EQ(camera.requests.size(), 2u);
}

TEST_F(TouptekProgram, PausesFollowTheVendorSoftware)
{
    std::vector<milliseconds> pauses;
    for (auto step = std::to_underlying(Step::halt); step <= std::to_underlying(Step::run); ++step)
    {
        pauses.push_back(pause_before(static_cast<Step>(step)));
    }
    // halt, stop, begin, arm, init, table, mode, settings, run
    EXPECT_EQ(pauses, (std::vector<milliseconds>{0ms, 100ms, 0ms, 100ms, 100ms, 6ms, 6ms, 26ms, 0ms}));
}
