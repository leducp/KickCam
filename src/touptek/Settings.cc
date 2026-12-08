#include <algorithm>
#include <cmath>
#include <utility>

#include "touptek/Settings.h"

namespace kickcam::touptek
{
    namespace
    {
        constexpr double CLOCK = 27.0; // MHz
    }

    Settings defaults(Model const& model)
    {
        Settings settings{};
        settings.pixel_format = model.pixel_format_8bit;
        settings.width = model.sensor_width;
        settings.height = model.sensor_height;
        return settings;
    }

    Mode mode_of(Model const& model, Settings const& settings)
    {
        bool const deep = settings.pixel_format == model.pixel_format_16bit;
        if (settings.binning == 2)
        {
            if (deep)
            {
                return Mode::binned_16bit;
            }
            return Mode::binned_8bit;
        }
        if (deep)
        {
            return Mode::full_16bit;
        }
        return Mode::full_8bit;
    }

    uint32_t payload_size(Model const& model, Settings const& settings)
    {
        uint32_t bytes_per_pixel = 1;
        if (settings.pixel_format == model.pixel_format_16bit)
        {
            bytes_per_pixel = 2;
        }
        return settings.width * settings.height * bytes_per_pixel;
    }

    uint32_t width_max(Model const& model, uint32_t binning)
    {
        return model.sensor_width / binning / model.width_step * model.width_step;
    }

    uint32_t height_max(Model const& model, uint32_t binning)
    {
        return model.sensor_height / binning;
    }

    uint32_t offset_x_step(Model const& model, uint32_t binning)
    {
        if (binning == 1)
        {
            return model.offset_x_step;
        }
        return model.binned_offset_x_step;
    }

    Timing timing(Model const& model, Settings const& settings)
    {
        Timing result{};
        result.line_period = model.line_periods[std::to_underlying(mode_of(model, settings))];
        uint32_t frame_lines = settings.height + model.frame_lines_extra;
        if (settings.binning == 2)
        {
            frame_lines = model.binned_frame_lines;
        }
        // Rounded half up, as the vendor software does.
        auto const lines = static_cast<uint32_t>(std::floor(settings.exposure * CLOCK / result.line_period + 0.5));
        result.frame_length = std::max(frame_lines, lines + model.shutter_min);
        result.shutter = result.frame_length - lines;
        return result;
    }

    double frame_rate(Model const& model, Settings const& settings)
    {
        Timing const t = timing(model, settings);
        return CLOCK * 1e6 / (static_cast<double>(t.frame_length) * t.line_period);
    }

    uint16_t black_level_code(Model const& model, Settings const& settings)
    {
        if (mode_of(model, settings) == Mode::full_8bit)
        {
            return static_cast<uint16_t>(settings.black_level / 16);
        }
        return static_cast<uint16_t>(settings.black_level);
    }
}
