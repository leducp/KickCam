#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <vector>

#include "common/helpers.h"
#include "kickcam/PixelFormat.h"
#include "playerone/CameraDevice.h"
#include "playerone/Model.h"
#include "playerone/Program.h"
#include "playerone/helpers.h"
#include "finish.h"

using namespace kickcam;
using namespace kickcam::playerone;

namespace
{
    Wire power_up_sequence()
    {
        Wire wire;
        wire.read(0xA3, 0, 20).read(0xA2, 0, 1).read(0xC2, 0x2B, 5)
        .controller(0x00, 0x04).controller(0x00, 0x00)
        .sensor(0x19e, 0x01).sensor(0x000, 0x04)
        .sensor(0x028, 0x04).sensor(0x0c6, 0x08).sensor(0x1c0, 0x0a).sensor(0x1c9, 0xdf)
        .sensor(0x4aa, 0x03).sensor(0x4cf, 0x02).sensor(0x67a, 0x33).sensor(0x053, 0x04)
        .sensor(0x111, 0x02).sensor(0x0ae, 0x01).sensor(0x113, 0x00).sensor(0x120, 0xbc).sensor(0x121, 0x01)
        .sensor(0x002, 0x10).sensor(0x005, 0x01).sensor(0x046, 0x07);
        return wire;
    }

    Wire wake_sequence()
    {
        Wire wire = power_up_sequence();
        wire.controller(0x00, 0x00).sensor(0x19e, 0x05).sensor(0x000, 0x05).stream(false)
        .controller(0x00, 0x01).controller(0x19, 0x01);
        return wire;
    }

    void normal_10bit_table(Wire& wire)
    {
        wire
        .sensor(0x001, 0x80)
        .sensor(0x025, 0x04)
        .sensor(0x052, 0x78)
        .sensor(0x05a, 0x5d)
        .sensor(0x05b, 0x00)
        .sensor(0x0cc, 0x35)
        .sensor(0x0d1, 0x3d)
        .sensor(0x2f0, 0x64)
        .sensor(0x2f4, 0x55)
        .sensor(0x48f, 0x53)
        .sensor(0x49a, 0x53)
        .sensor(0x509, 0x53)
        .sensor(0x50f, 0x39)
        .sensor(0x512, 0xb8)
        .sensor(0x513, 0xb8)
        .sensor(0x514, 0xb8)
        .sensor(0x51f, 0x3c)
        .sensor(0x553, 0x53)
        .sensor(0x603, 0x2d)
        .sensor(0x62a, 0x62)
        .sensor(0x630, 0x60)
        .sensor(0x646, 0x57)
        .sensor(0x64a, 0x57)
        .sensor(0xa2f, 0xaf)
        .sensor(0xa36, 0xaf)
        .sensor(0x058, 0x20)
        .sensor(0x059, 0x00)
        .sensor(0x060, 0x76)
        .sensor(0x061, 0x00)
        .sensor(0x0ab, 0x02)
        .sensor(0x0d5, 0x00)
        .sensor(0x0d7, 0x80)
        .sensor(0x112, 0x02)
        .sensor(0x2f6, 0x22)
        .sensor(0x55c, 0x19)
        .sensor(0x55d, 0x17)
        .sensor(0x562, 0x19)
        .sensor(0x563, 0x17)
        .sensor(0x56b, 0x20)
        .sensor(0x56c, 0x1e)
        .sensor(0x56e, 0x20)
        .sensor(0x56f, 0x1e)
        .sensor(0x581, 0x04)
        .sensor(0x583, 0x20)
        .sensor(0x596, 0x19)
        .sensor(0x597, 0x14)
        .sensor(0x598, 0x19)
        .sensor(0x599, 0x14)
        .sensor(0x59a, 0x04)
        .sensor(0x635, 0x19)
        .sensor(0x636, 0x15)
        .sensor(0x637, 0x19)
        .sensor(0x638, 0x15)
        .sensor(0x63a, 0x19)
        .sensor(0x63b, 0x15)
        .sensor(0x63c, 0x19)
        .sensor(0x63d, 0x15)
        .sensor(0x63f, 0x19)
        .sensor(0x640, 0x15)
        .sensor(0x641, 0x19)
        .sensor(0x642, 0x15)
        .sensor(0x66d, 0x00)
        .sensor(0x66e, 0x00)
        .sensor(0x673, 0x00)
        .sensor(0x674, 0x00)
        .sensor(0x676, 0x00)
        .sensor(0x677, 0x00)
        .sensor(0x679, 0x07)
        .sensor(0x68a, 0x80)
        .sensor(0x187, 0x04)
        ;
    }

    std::vector<uint8_t> last_write(FakePlayerOne const& camera, uint8_t request, uint16_t reg)
    {
        std::vector<uint8_t> data;
        for (UsbRequest const& sent : camera.requests)
        {
            if (sent.request == request and sent.index == reg)
            {
                data = sent.data;
            }
        }
        return data;
    }

    int last_value(FakePlayerOne const& camera, uint16_t reg)
    {
        int value = -1;
        for (UsbRequest const& sent : camera.requests)
        {
            if (sent.request == 0xC0 and sent.index == reg)
            {
                value = sent.value;
            }
        }
        return value;
    }

    class PlayerOneProgram : public testing::Test
    {
    protected:
        void SetUp() override
        {
            auto owned = std::make_unique<FakePlayerOne>();
            camera = owned.get();
            auto opened = tools::finish(open_device(std::move(owned), SATURN_C_SQR, "Player One", "Saturn-C SQR"));
            ASSERT_TRUE(opened);
            device.reset(static_cast<CameraDevice*>(opened->release()));
        }

        FakePlayerOne* camera{nullptr};
        std::unique_ptr<CameraDevice> device;
    };
}

TEST_F(PlayerOneProgram, OpenWritesTheInitSequence)
{
    Wire expected = wake_sequence();
    normal_10bit_table(expected);
    expected.sensor_burst(0x008, {0xc2, 0x0b}).sensor_burst(0x18c, {0xc4, 0x0b})
    .controller(0x02, 0x01).controller(0x04, 0x80).controller(0x38, 0x00)
    .controller_burst(0x0C, {0xc0, 0x0b, 0xc0, 0x0b, 0x00, 0x84, 0x22, 0x00})
    .sensor_burst(0x040, {0x08, 0x00, 0x08, 0x00})
    .sensor_burst(0x006, {0x0f, 0x00}).sensor_burst(0x0a6, {0x00, 0x00}).sensor(0x0a5, 0x01)
    .controller_burst(0x08, {0x00, 0x00, 0x12, 0x00})
    .sensor_burst(0x016, {0xa6, 0x03}).controller_burst(0x28, {0x23, 0x00})
    .controller_burst(0x14, {0x9b, 0x00, 0x57, 0x0c, 0x00}).controller(0x03, 0x00)
    .controller_burst(0x20, {0x1a, 0x06, 0x00, 0x00})
    .sensor(0x02d, 0x00).attenuator(0x22).sensor(0x04d, 0x08).sensor(0x1c4, 0x12).sensor(0x1c5, 0x12).sensor(0x1c6, 0x12)
    .sensor_burst(0x030, {0xab, 0x04})
    .sensor_burst(0x040, {0x08, 0x00, 0x08, 0x00})
    .controller(0x19, 0x01).controller_burst(0x1A, {0x00, 0x40, 0x00, 0x40, 0x00, 0x40})
    .read(0xA8, 0, 8)
    .controller(0x25, 0x00);
    EXPECT_EQ(camera->requests, expected.requests);
}

TEST(PlayerOneOpening, TheSensorWakesOnlyAfterThePowerUpPause)
{
    auto owned = std::make_unique<FakePlayerOne>();
    FakePlayerOne* camera = owned.get();
    auto const before = steady_clock::now();
    auto opening = open_device(std::move(owned), SATURN_C_SQR, "Player One", "Saturn-C SQR");
    ASSERT_TRUE(opening);
    EXPECT_EQ(camera->requests, power_up_sequence().requests);
    EXPECT_GE((*opening)->ready_at(), before + POWER_UP_PAUSE);

    steady_clock::time_point const ready_at = (*opening)->ready_at();
    auto opened = (*opening)->step();
    if (opened)
    {
        EXPECT_GE(steady_clock::now(), ready_at);
    }
    else
    {
        EXPECT_EQ(error_of(opened), Errc::again);
        EXPECT_EQ(camera->requests, power_up_sequence().requests);
        opened = tools::finish(std::move(opening));
    }
    ASSERT_TRUE(opened);
    std::vector<UsbRequest> const woken = wake_sequence().requests;
    ASSERT_GE(camera->requests.size(), woken.size());
    EXPECT_TRUE(std::equal(woken.begin(), woken.end(), camera->requests.begin()));
}

TEST_F(PlayerOneProgram, GeometryFollowsTheWindow)
{
    Settings settings = defaults(SATURN_C_SQR);
    settings.pixel_format = pfnc::BayerRG16;
    settings.width = 1000;
    settings.height = 750;
    settings.offset_x = 512;
    settings.offset_y = 256;
    camera->requests.clear();
    ASSERT_TRUE(apply(device->requests(), SATURN_C_SQR, settings));
    EXPECT_EQ(last_write(*camera, 0xC1, 0x0C), (std::vector<uint8_t>{0xe8, 0x03, 0xee, 0x02, 0xd8, 0xb8, 0x05, 0x00}));
    EXPECT_EQ(last_write(*camera, 0xB1, 0x008), (std::vector<uint8_t>{0xf0, 0x02}));
    EXPECT_EQ(last_write(*camera, 0xB1, 0x18c), (std::vector<uint8_t>{0xec, 0x03}));
    EXPECT_EQ(last_write(*camera, 0xB1, 0x006), (std::vector<uint8_t>{0x0f, 0x01}));
    EXPECT_EQ(last_write(*camera, 0xB1, 0x0a6), (std::vector<uint8_t>{0x20, 0x00}));
    EXPECT_EQ(camera->requests[0], (UsbRequest{0x40, 0xB0, 0x40, 0x001, {}}));

    settings.binning = 2;
    settings.width = 500;
    settings.height = 300;
    settings.offset_x = 100;
    settings.offset_y = 50;
    settings.sum = true;
    camera->requests.clear();
    ASSERT_TRUE(apply(device->requests(), SATURN_C_SQR, settings));
    EXPECT_EQ(last_write(*camera, 0xC1, 0x0C), (std::vector<uint8_t>{0xe8, 0x03, 0x58, 0x02, 0xf8, 0x24, 0x01, 0x00}));
    EXPECT_EQ(last_write(*camera, 0xB1, 0x008), (std::vector<uint8_t>{0x5a, 0x02}));
    EXPECT_EQ(last_write(*camera, 0xB1, 0x006), (std::vector<uint8_t>{0x73, 0x00}));
    EXPECT_EQ(last_write(*camera, 0xB1, 0x0a6), (std::vector<uint8_t>{0x0c, 0x00}));
    EXPECT_EQ(last_value(*camera, 0x04), 0x91);
    EXPECT_EQ(last_value(*camera, 0x02), 0x82);
}

TEST_F(PlayerOneProgram, LowNoiseUsesItsTableAndRows)
{
    Settings settings = defaults(SATURN_C_SQR);
    settings.mode = SensorMode::low_noise;
    camera->requests.clear();
    ASSERT_TRUE(apply(device->requests(), SATURN_C_SQR, settings));
    EXPECT_EQ(camera->requests[0], (UsbRequest{0x40, 0xB0, 0x81, 0x001, {}}));
    EXPECT_EQ(last_write(*camera, 0xB1, 0x008), (std::vector<uint8_t>{0xc0, 0x0b}));

    settings.pixel_format = pfnc::BayerRG16;
    settings.black_level = 100;
    camera->requests.clear();
    ASSERT_TRUE(apply(device->requests(), SATURN_C_SQR, settings));
    EXPECT_EQ(camera->requests[0], (UsbRequest{0x40, 0xB0, 0x41, 0x001, {}}));
    EXPECT_EQ(last_write(*camera, 0xB1, 0x040), (std::vector<uint8_t>{100, 0, 100, 0}));
}

TEST_F(PlayerOneProgram, LongExposureSetsTheLongMode)
{
    Settings settings = defaults(SATURN_C_SQR);
    settings.exposure = 3'000'000.0;
    camera->requests.clear();
    ASSERT_TRUE(apply(device->requests(), SATURN_C_SQR, settings));
    EXPECT_EQ(last_value(*camera, 0x03), 0x01);
    EXPECT_EQ(last_write(*camera, 0xB1, 0x016), (std::vector<uint8_t>{0x02, 0x00}));
    EXPECT_EQ(last_write(*camera, 0xC1, 0x20), (std::vector<uint8_t>{0x0e, 0x27, 0x07, 0x00}));
}
