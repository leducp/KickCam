#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include <array>

#include "realsense/Xu.h"
#include "FakeXu.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::realsense;
using testing::ElementsAre;

TEST(RealSenseXu, GetsReachEitherUnit)
{
    FakeXu device = d455();
    Xu xu{device.query()};
    std::array<uint8_t, 2> power{};
    ASSERT_TRUE(xu.query(DEPTH_UNIT, selector::LASER_POWER, request::GET_MAX, power));
    EXPECT_THAT(power, ElementsAre(0x68, 0x01));
    std::array<uint8_t, 1> info{};
    EXPECT_EQ(error_of(xu.query(COLOR_UNIT, 1, request::GET_INFO, info)), std::errc::no_such_file_or_directory);
}

TEST(RealSenseXu, SetsReachTheDevice)
{
    FakeXu device = d455();
    Xu xu{device.query()};
    std::array<uint8_t, 2> power{0x2C, 0x01};
    ASSERT_TRUE(xu.query(DEPTH_UNIT, selector::LASER_POWER, request::SET_CUR, power));
    EXPECT_THAT(device.requests, ElementsAre(FakeXu::Request{selector::LASER_POWER, request::SET_CUR, {0x2C, 0x01}}));
}

TEST(RealSenseXuDeathTest, RequestsOffTheListAbort)
{
    FakeXu device = d455();
    Xu xu{device.query()};
    std::array<uint8_t, 1024> monitor{};
    std::array<uint8_t, 1> one{};
    std::array<uint8_t, 2> two{};
    std::array<uint8_t, 4> four{};
    EXPECT_DEATH(static_cast<void>(xu.query(DEPTH_UNIT, selector::HARDWARE_MONITOR, request::SET_CUR, monitor)), "");
    EXPECT_DEATH(static_cast<void>(xu.query(DEPTH_UNIT, selector::HARDWARE_MONITOR, request::GET_CUR, monitor)), "");
    EXPECT_DEATH(static_cast<void>(xu.query(DEPTH_UNIT, selector::HARDWARE_MONITOR, request::GET_INFO, one)), "");
    EXPECT_DEATH(static_cast<void>(xu.query(DEPTH_UNIT, 5, request::SET_CUR, one)), "");
    EXPECT_DEATH(static_cast<void>(xu.query(DEPTH_UNIT, 6, request::SET_CUR, one)), "");
    EXPECT_DEATH(static_cast<void>(xu.query(DEPTH_UNIT, 8, request::SET_CUR, one)), "");
    EXPECT_DEATH(static_cast<void>(xu.query(DEPTH_UNIT, selector::TEMPERATURES, request::SET_CUR, four)), "");
    EXPECT_DEATH(static_cast<void>(xu.query(DEPTH_UNIT, selector::EMITTER, request::SET_CUR, two)), "");
    EXPECT_DEATH(static_cast<void>(xu.query(DEPTH_UNIT, selector::EXPOSURE, request::SET_CUR, two)), "");
    EXPECT_DEATH(static_cast<void>(xu.query(COLOR_UNIT, 1, request::SET_CUR, one)), "");
    EXPECT_DEATH(static_cast<void>(xu.query(4, selector::EMITTER, request::GET_CUR, one)), "");
    EXPECT_DEATH(static_cast<void>(xu.query(DEPTH_UNIT, selector::EMITTER, 0x02, one)), "");
    EXPECT_DEATH(static_cast<void>(xu.query(DEPTH_UNIT, selector::EMITTER, 0x88, one)), "");
}
