#ifndef KICKCAM_PLAYERONE_SETTINGS_H
#define KICKCAM_PLAYERONE_SETTINGS_H

#include <array>
#include <cstdint>

#include "playerone/Model.h"

namespace kickcam::playerone
{
    enum class SensorMode : uint32_t
    {
        normal = 0,
        low_noise = 1,
    };

    constexpr uint32_t SIZE_MIN = 64;
    constexpr uint32_t BINNING_MAX = 4;
    constexpr double EXPOSURE_MIN = 10.0;            // us
    constexpr double EXPOSURE_MAX = 3'600'000'000.0; // us
    constexpr double LONG_EXPOSURE = 2'000'000.0;    // us: from here the host times the exposure
    constexpr double RATE_MIN = 2.0;                 // Hz: a lower cap would overflow the 16-bit shutter register
    constexpr double RATE_MAX = 1000.0;
    constexpr uint32_t THROUGHPUT_MIN = 35;          // percent
    constexpr uint64_t LINK_RATE = 410'600'000;      // bytes per second at 100 percent
    constexpr uint32_t BLACK_LEVEL_MAX = 1500;
    constexpr uint16_t BALANCE_UNITY = 0x4000;
    constexpr uint16_t BALANCE_MIN = 4116;           // 16384 x 10^-0.6
    constexpr uint16_t BALANCE_MAX = 65226;          // 16384 x 10^0.6

    // What the camera is programmed with at the next acquisition start; the camera cannot be read back.
    struct Settings
    {
        uint32_t pixel_format;
        uint32_t width;
        uint32_t height;
        uint32_t offset_x{0};
        uint32_t offset_y{0};
        uint32_t binning{1};
        bool sum{false};
        SensorMode mode{SensorMode::normal};
        bool single_frame{false};
        double exposure{10'000.0}; // us
        bool rate_enabled{false};
        double rate{10.0};         // Hz
        uint32_t throughput{90};   // percent of LINK_RATE
        uint32_t gain{0};          // 0.1 dB
        uint32_t black_level{35};  // 12-bit codes
        std::array<uint16_t, 3> balance{BALANCE_UNITY, BALANCE_UNITY, BALANCE_UNITY}; // red, green, blue
    };

    // Full sensor, 8-bit: the settings the open sequence programs.
    Settings defaults(Model const& model);

    bool sixteen_bit(Model const& model, Settings const& settings);
    uint32_t payload_size(Model const& model, Settings const& settings);
    Table table_of(Model const& model, Settings const& settings);

    uint32_t width_max(Model const& model, uint32_t binning);
    uint32_t height_max(Model const& model, uint32_t binning);
    // Keeps the sensor offset a multiple of 16.
    uint32_t offset_x_increment(uint32_t binning);

    struct Timing
    {
        uint16_t line_period;  // HMAX, 0.1 us
        uint32_t frame_length; // VMAX, in units of HMAX x 50 ns
        uint16_t shutter;      // SHR
        uint32_t ticks;        // exposure in 6.4 us ticks
        bool long_exposure;
    };

    Timing timing(Model const& model, Settings const& settings);

    // The frames per second the settings give, VMAX x HMAX x 50 ns apart; from LONG_EXPOSURE, one per exposure.
    double frame_rate(Model const& model, Settings const& settings);

    // The USB pacing register for a throughput percentage.
    uint16_t pacing(uint32_t throughput);

    struct GainWrites
    {
        uint8_t m;
        uint8_t attenuation;
        uint8_t k;
        uint8_t q1;
        uint8_t q2;
        uint16_t code;
    };

    GainWrites gain_writes(Model const& model, uint32_t gain);

    // The black level in the readout's codes.
    uint16_t black_level_code(Model const& model, Settings const& settings);
}

#endif
