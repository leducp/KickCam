#ifndef KICKCAM_TOUPTEK_SETTINGS_H
#define KICKCAM_TOUPTEK_SETTINGS_H

#include <cstdint>

#include "touptek/Model.h"

namespace kickcam::touptek
{
    constexpr double EXPOSURE_MIN = 244.0;           // us
    constexpr double EXPOSURE_MAX = 1'000'000'000.0; // us
    constexpr uint32_t BINNING_MAX = 2;

    // What the camera is programmed with at the next acquisition start; exposure, gain and black level also while
    // acquiring.
    struct Settings
    {
        uint32_t pixel_format;
        uint32_t width;
        uint32_t height;
        uint32_t offset_x{0};
        uint32_t offset_y{0};
        uint32_t binning{1};
        bool single_frame{false};
        bool triggered{false};
        double exposure{10'000.0}; // us
        uint32_t gain{0};          // 0.1 dB
        uint32_t black_level{0};   // 14-bit codes
    };

    // Full sensor, 8-bit.
    Settings defaults(Model const& model);

    Mode mode_of(Model const& model, Settings const& settings);
    uint32_t payload_size(Model const& model, Settings const& settings);

    uint32_t width_max(Model const& model, uint32_t binning);
    uint32_t height_max(Model const& model, uint32_t binning);
    uint32_t offset_x_step(Model const& model, uint32_t binning);

    struct Timing
    {
        uint16_t line_period;  // HMAX, 27 MHz clocks
        uint32_t frame_length; // lines
        uint32_t shutter;      // SHS, lines
    };

    Timing timing(Model const& model, Settings const& settings);

    // Frames per second at these settings.
    double frame_rate(Model const& model, Settings const& settings);

    // The black level register, in the units of the mode's readout.
    uint16_t black_level_code(Model const& model, Settings const& settings);
}

#endif
