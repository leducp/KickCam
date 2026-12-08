#ifndef KICKCAM_TESTS_UNIT_UVC_HELPERS_H
#define KICKCAM_TESTS_UNIT_UVC_HELPERS_H

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <optional>

#include "kickcam/genapi/NodeMap.h"
#include "uvc/Model.h"
#include "uvc/Registers.h"
#include "FakeBackend.h"
#include "common/helpers.h"

namespace kickcam::uvc
{
    constexpr uint32_t fourcc(char a, char b, char c, char d)
    {
        return static_cast<uint32_t>(a) | (static_cast<uint32_t>(b) << 8) | (static_cast<uint32_t>(c) << 16)
               | (static_cast<uint32_t>(d) << 24);
    }

    constexpr uint32_t MJPG = fourcc('M', 'J', 'P', 'G');
    constexpr uint32_t YUYV = fourcc('Y', 'U', 'Y', 'V');
    constexpr uint32_t UYVY = fourcc('U', 'Y', 'V', 'Y');
    constexpr uint32_t GREY = fourcc('G', 'R', 'E', 'Y');
    constexpr uint32_t Y8I = fourcc('Y', '8', 'I', ' ');
    constexpr uint32_t Y12I = fourcc('Y', '1', '2', 'I');
    constexpr uint32_t Z16 = fourcc('Z', '1', '6', ' ');
    constexpr uint32_t BG12 = fourcc('B', 'G', '1', '2');

    namespace webcam_control
    {
        constexpr std::size_t BRIGHTNESS = 0;
        constexpr std::size_t GAMMA = 4;
        constexpr std::size_t WHITE_BALANCE_AUTOMATIC = 7;
        constexpr std::size_t PRIVACY = 9;
        constexpr std::size_t POWER_LINE_FREQUENCY = 10;
        constexpr std::size_t AUTO_EXPOSURE = 11;
        constexpr std::size_t WHITE_BALANCE_TEMPERATURE = 12;
        constexpr std::size_t EXPOSURE_TIME = 13;
    }

    namespace tegra_control
    {
        constexpr std::size_t GAIN = 0;
        constexpr std::size_t EXPOSURE = 1;
    }

    namespace d455_colour_control
    {
        constexpr std::size_t GAIN = 0;
        constexpr std::size_t AUTO_EXPOSURE = 1;
    }

    // Integrated webcam with MJPG and YUYV at 30 fps, no gain and gaps in the auto exposure menu.
    Model webcam();

    // The RealSense D455 depth node: Z16, and gain as its only control.
    Model d455_depth();

    // D455 colour exposes YUYV, gain and the Manual and Aperture Priority exposure modes.
    Model d455_colour();

    // D455 infrared lists GREY twice, UYVY, and two interleaved formats outside PFNC (Y8I and Y12I).
    Model d455_infrared();

    // Jetson tegra-video exposes 64-bit gain, exposure and frame rate controls and BG12 in 16-bit words.
    Model tegra_head();

    class UvcTest : public testing::Test
    {
    protected:
        testing::AssertionResult open(Model model, Mode mode);

        FakeBackend backend;
        std::optional<Registers> registers;
        std::optional<genapi::NodeMap> map;
    };
}

#endif
