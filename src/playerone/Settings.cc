#include <algorithm>
#include <cmath>
#include <numeric>

#include "playerone/Settings.h"

namespace kickcam::playerone
{
    namespace
    {
        struct Pacing
        {
            uint32_t throughput;
            uint16_t value;
        };

        // The Saturn-C SQR interpolation stays within one count of the measured points.
        constexpr std::array<Pacing, 6> PACING
        {{
            {100, 0x0007}, {90, 0x0023}, {75, 0x005e}, {60, 0x00b5}, {50, 0x010d}, {35, 0x01ee},
        }};
    }

    Settings defaults(Model const& model)
    {
        Settings settings{};
        settings.pixel_format = model.pixel_format_8bit;
        settings.width = model.sensor_width;
        settings.height = model.sensor_height;
        return settings;
    }

    bool sixteen_bit(Model const& model, Settings const& settings)
    {
        return settings.pixel_format == model.pixel_format_16bit;
    }

    uint32_t payload_size(Model const& model, Settings const& settings)
    {
        uint32_t bytes_per_pixel = 1;
        if (sixteen_bit(model, settings))
        {
            bytes_per_pixel = 2;
        }
        return settings.width * settings.height * bytes_per_pixel;
    }

    Table table_of(Model const& model, Settings const& settings)
    {
        bool const deep = sixteen_bit(model, settings);
        if (settings.mode == SensorMode::low_noise)
        {
            if (deep)
            {
                return LOW_NOISE_12BIT;
            }
            return LOW_NOISE_10BIT;
        }
        if (deep)
        {
            return NORMAL_12BIT;
        }
        return NORMAL_10BIT;
    }

    uint32_t width_max(Model const& model, uint32_t binning)
    {
        return model.sensor_width / binning / 4 * 4;
    }

    uint32_t height_max(Model const& model, uint32_t binning)
    {
        return model.sensor_height / binning / 2 * 2;
    }

    uint32_t offset_x_increment(uint32_t binning)
    {
        return 16 / std::gcd(16u, binning);
    }

    Timing timing(Model const& model, Settings const& settings)
    {
        LinePeriods const& periods = model.line_periods;
        uint32_t const window_width = settings.width * settings.binning;
        uint32_t const window_height = settings.height * settings.binning;

        Timing result{};
        switch (table_of(model, settings))
        {
            case NORMAL_10BIT:
            {
                result.line_period = periods.normal_10bit_wide;
                if (window_width <= periods.narrow_width)
                {
                    result.line_period = periods.normal_10bit_narrow;
                }
                break;
            }
            case NORMAL_12BIT:    { result.line_period = periods.normal_12bit;    break; }
            case LOW_NOISE_10BIT: { result.line_period = periods.low_noise_10bit; break; }
            case LOW_NOISE_12BIT: { result.line_period = periods.low_noise_12bit; break; }
            case TABLES:          { break; }
        }
        uint64_t const line_period = result.line_period;

        // The frame period, VMAX x HMAX x 50 ns, must let the link carry the payload at the throughput limit.
        uint64_t floor = window_height + model.frame_lines_extra;
        uint64_t const link = uint64_t{payload_size(model, settings)} * 2'000'000'000 / (settings.throughput * LINK_RATE * line_period);
        floor = std::max(floor, link);
        if (settings.rate_enabled)
        {
            floor = std::max(floor, static_cast<uint64_t>(2e7 / (settings.rate * static_cast<double>(line_period))));
        }

        result.ticks = static_cast<uint32_t>(std::floor(settings.exposure * 10.0 / 64.0));
        result.long_exposure = settings.exposure >= LONG_EXPOSURE;
        uint64_t frame_length = floor;
        uint64_t shutter = 2;
        if (not result.long_exposure)
        {
            uint64_t const lines = static_cast<uint64_t>(std::llround(20.0 * settings.exposure / static_cast<double>(line_period)));
            if (lines + 1 > floor)
            {
                frame_length = lines + 1;
            }
            else if (settings.mode == SensorMode::normal)
            {
                shutter = std::min((frame_length - lines) / 2, frame_length / 2 - 2);
            }
            else
            {
                shutter = frame_length - lines;
            }
            shutter = std::max<uint64_t>(shutter, 2);
        }
        result.frame_length = static_cast<uint32_t>(frame_length);
        result.shutter = static_cast<uint16_t>(shutter);
        return result;
    }

    double frame_rate(Model const& model, Settings const& settings)
    {
        Timing const frame = timing(model, settings);
        if (frame.long_exposure)
        {
            return 1e6 / settings.exposure;
        }
        double const rate = 2e7 / (static_cast<double>(frame.frame_length) * frame.line_period);
        if (settings.rate_enabled)
        {
            return std::min(settings.rate, rate);
        }
        return rate;
    }

    uint16_t pacing(uint32_t throughput)
    {
        for (Pacing const& point : PACING)
        {
            if (point.throughput == throughput)
            {
                return point.value;
            }
        }
        return static_cast<uint16_t>(7 + 262 * (100 - throughput) / throughput);
    }

    GainWrites gain_writes(Model const& model, uint32_t gain)
    {
        GainBand const* band = &model.gain_bands.front();
        for (GainBand const& candidate : model.gain_bands)
        {
            if (gain >= candidate.first)
            {
                band = &candidate;
            }
        }
        double const analog = (static_cast<int>(gain) + band->analog_offset) / 10.0; // dB
        double const code = std::floor(4095.0 * (1.0 - std::pow(10.0, -analog / 20.0)));
        GainWrites writes{band->m, band->attenuation, band->k, band->q1, band->q2, 0};
        writes.code = static_cast<uint16_t>(std::clamp(code, 0.0, 4077.0));
        return writes;
    }

    uint16_t black_level_code(Model const& model, Settings const& settings)
    {
        if (sixteen_bit(model, settings))
        {
            return static_cast<uint16_t>(settings.black_level);
        }
        return static_cast<uint16_t>(settings.black_level / 4);
    }
}
