#ifndef KICKCAM_UVC_MODEL_H
#define KICKCAM_UVC_MODEL_H

#include <cstdint>
#include <string>
#include <vector>

#include "kickcam/DeviceInfo.h"

namespace kickcam::uvc
{
    // What a control does, whatever the platform calls it.
    enum class Meaning
    {
        none,
        exposure_time_100us,
        exposure_time_us,
        exposure_auto,      // a menu with the exposure_mode indexes
        exposure_auto_bool, // a boolean
        gain,               // in the device's own units
        gain_auto,          // a boolean
        white_balance_auto, // a boolean
        gamma_x100,
        focus_auto,         // a boolean
        iris_x100,          // the f-number
    };

    // Menu indexes of a Meaning::exposure_auto control.
    namespace exposure_mode
    {
        constexpr int64_t AUTO = 0;
        constexpr int64_t MANUAL = 1;
        constexpr int64_t SHUTTER_PRIORITY = 2;
        constexpr int64_t APERTURE_PRIORITY = 3;
    }

    enum class ControlType
    {
        integer,
        integer64,
        boolean,
        menu,
        integer_menu,
        button,
        bitmask,
    };

    struct MenuEntry
    {
        int64_t index;    // what the control takes
        std::string name; // menu: the device's label
        int64_t value;    // integer menu: the number the index stands for
    };

    struct Control
    {
        std::string name; // the device's name: "Power Line Frequency"
        Meaning meaning;
        ControlType type;
        int64_t minimum;
        int64_t maximum;
        int64_t step;
        std::vector<MenuEntry> entries; // only the valid ones: indexes may have gaps
        bool read_only;
        bool write_only;
    };

    // Seconds per frame.
    struct Interval
    {
        uint32_t numerator;
        uint32_t denominator;

        bool operator==(Interval const&) const = default;
    };

    struct FrameSize
    {
        uint32_t width;
        uint32_t height;
        std::vector<Interval> intervals;
    };

    struct Format
    {
        uint32_t pixel_format; // PFNC value, 0 when PFNC has none
        uint32_t native;       // the platform's code: a V4L2 fourcc
        std::vector<FrameSize> sizes;
    };

    struct Model
    {
        DeviceInfo info;
        std::vector<Control> controls;
        std::vector<Format> formats;
        bool gain_locked_by_auto_exposure{false}; // RealSense colour: the firmware refuses gain unless exposure is manual
    };
}

#endif
