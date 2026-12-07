#ifndef KICKCAM_REALSENSE_XU_H
#define KICKCAM_REALSENSE_XU_H

#include <array>
#include <cstdint>
#include <functional>
#include <span>

#include "kickcam/Error.h"

namespace kickcam::realsense
{
    // UVC request codes.
    namespace request
    {
        constexpr uint8_t SET_CUR = 0x01;
        constexpr uint8_t GET_CUR = 0x81;
        constexpr uint8_t GET_MIN = 0x82;
        constexpr uint8_t GET_MAX = 0x83;
        constexpr uint8_t GET_RES = 0x84;
        constexpr uint8_t GET_LEN = 0x85;
        constexpr uint8_t GET_INFO = 0x86;
        constexpr uint8_t GET_DEF = 0x87;
    }

    // Unit ids of the extension units, in the depth and the colour functions.
    constexpr uint8_t DEPTH_UNIT = 3;
    constexpr uint8_t COLOR_UNIT = 8;

    // Selectors of the depth unit.
    namespace selector
    {
        constexpr uint8_t HARDWARE_MONITOR = 1;
        constexpr uint8_t EMITTER = 2;
        constexpr uint8_t EXPOSURE = 3;
        constexpr uint8_t LASER_POWER = 4;
        constexpr uint8_t TEMPERATURES = 9;
        constexpr uint8_t AUTO_EXPOSURE = 11;
        constexpr uint8_t THERMAL_COMPENSATION = 15;
        constexpr uint8_t EMITTER_FREQUENCY = 16;
        constexpr uint8_t AUTO_EXPOSURE_MODE = 17;
    }

    // EBUSY, the answer of a device still applying a request, as Errc::busy.
    std::error_code mapped(std::error_code error);

    // D455: GET_CUR answers EBUSY for about 100 ms after a SET_CUR, while the device applies it. Repeats query while it
    // fails with Errc::busy, for up to 1 s.
    result<void> when_ready(std::function<result<void>()> const& query);

    struct Settable
    {
        uint8_t selector;
        uint16_t size;
    };

    // The only depth unit controls SET_CUR reaches, with their exact size.
    constexpr std::array<Settable, 7> SETTABLE
    {{
        {selector::EMITTER, 1},
        {selector::EXPOSURE, 4},
        {selector::LASER_POWER, 2},
        {selector::AUTO_EXPOSURE, 1},
        {selector::THERMAL_COMPENSATION, 1},
        {selector::EMITTER_FREQUENCY, 2},
        {selector::AUTO_EXPOSURE_MODE, 1},
    }};

    // Sends one request to an extension unit: data is what SET_CUR sends, or receives what a GET reads. Failures are
    // errno values.
    using Query = std::function<result<void>(uint8_t unit, uint8_t selector, uint8_t request, std::span<uint8_t> data)>;

    // The only path to the extension units. A request off the allowlist aborts, in release builds too: the hardware
    // monitor and the other depth unit controls can rewrite the calibration, the flash or the presets.
    class Xu
    {
    public:
        Xu(Query query);

        // Any GET on either unit except the hardware monitor; SET_CUR on the depth unit, for SETTABLE only.
        result<void> query(uint8_t unit, uint8_t selector, uint8_t request, std::span<uint8_t> data);

    private:
        Query query_;
    };
}

#endif
