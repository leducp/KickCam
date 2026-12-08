#ifndef KICKCAM_TOUPTEK_MODEL_H
#define KICKCAM_TOUPTEK_MODEL_H

#include <array>
#include <cstddef>
#include <cstdint>

#include "kickcam/PixelFormat.h"

namespace kickcam::touptek
{
    struct SensorWrite
    {
        uint16_t reg;
        uint8_t value;
    };

    struct ModeWrite
    {
        bool controller;
        uint16_t reg;
        uint16_t value;
    };

    // Indexes the per-mode tables.
    enum class Mode : uint8_t
    {
        full_8bit,
        full_16bit,
        binned_8bit,
        binned_16bit,
    };

    constexpr std::size_t MODES = 4;

    constexpr std::size_t INIT_SIZE = 86;

    struct Model
    {
        uint16_t vendor_id;
        uint16_t product_id;
        char const* name;
        uint32_t sensor_width;
        uint32_t sensor_height;
        uint32_t pixel_format_8bit;
        uint32_t pixel_format_16bit;

        // Region of interest, at full resolution.
        uint32_t width_min;
        uint32_t width_step;
        uint32_t height_min;
        uint32_t offset_x_step;
        uint32_t offset_y_step;
        uint32_t binned_offset_x_step;

        // Sensor window registers = ROI + these; controller start registers.
        uint16_t window_x_extra;
        uint16_t window_width_extra;
        uint16_t window_height_extra;
        uint16_t start_x;
        uint16_t start_y;
        uint16_t binned_start_y;

        std::array<SensorWrite, INIT_SIZE> init;
        std::size_t init_pause; // index of the write the camera wants a pause before
        std::array<SensorWrite, 8> setup;
        std::array<std::array<ModeWrite, 6>, MODES> modes;
        std::array<uint16_t, MODES> line_periods; // HMAX, in 27 MHz clocks
        uint32_t frame_lines_extra;               // minimum frame length at full resolution = height + this
        uint32_t binned_frame_lines;              // minimum frame length when binned
        uint32_t shutter_min;                     // frame length = exposure lines + this, at least
        uint16_t gain_max;                        // 0.1 dB
        uint32_t black_level_max;                 // 14-bit codes
    };

    constexpr Model ALTAIR_178C3
    {
        .vendor_id = 0x16d0,
        .product_id = 0x0d80,
        .name = "ALTAIR178C3",
        .sensor_width = 3040,
        .sensor_height = 2048,
        .pixel_format_8bit = pfnc::BayerRG8,
        .pixel_format_16bit = pfnc::BayerRG16,
        .width_min = 80,
        .width_step = 80,
        .height_min = 2,
        .offset_x_step = 4,
        .offset_y_step = 2,
        .binned_offset_x_step = 80,
        .window_x_extra = 10,
        .window_width_extra = 32,
        .window_height_extra = 16,
        .start_x = 2,
        .start_y = 0x15,
        .binned_start_y = 15,
        .init =
        {{
            {0x3011, 0x00}, {0x301b, 0x00}, {0x3037, 0x08}, {0x3038, 0x00}, {0x3039, 0x00}, {0x30ad, 0x49}, {0x30af, 0x54}, {0x30b0, 0x33},
            {0x30b3, 0x0a}, {0x30c4, 0x30}, {0x3103, 0x03}, {0x3104, 0x08}, {0x3107, 0x10}, {0x310f, 0x01}, {0x32e5, 0x06}, {0x32e6, 0x00},
            {0x32e7, 0x1f}, {0x32e8, 0x00}, {0x32e9, 0x00}, {0x32ea, 0x00}, {0x32eb, 0x00}, {0x32ec, 0x00}, {0x32ee, 0x00}, {0x32f2, 0x02},
            {0x32f4, 0x00}, {0x32f5, 0x00}, {0x32f6, 0x00}, {0x32f7, 0x00}, {0x32f8, 0x00}, {0x32fc, 0x02}, {0x3310, 0x11}, {0x3338, 0x81},
            {0x333d, 0x00}, {0x3362, 0x00}, {0x336b, 0x02}, {0x336e, 0x11}, {0x33b4, 0xfe}, {0x33b5, 0x06}, {0x33b9, 0x00}, {0x310c, 0x01},
            {0x33be, 0x21}, {0x33bf, 0x21}, {0x33c0, 0x2c}, {0x33c1, 0x2c}, {0x33c2, 0x21}, {0x33c3, 0x2c}, {0x33c4, 0x20}, {0x33c5, 0x00},
            {0x311c, 0x1e}, {0x311d, 0x15}, {0x311e, 0x72}, {0x311f, 0x00}, {0x3120, 0x5c}, {0x3121, 0x00}, {0x3122, 0x72}, {0x3123, 0x00},
            {0x3124, 0xc7}, {0x3125, 0x01}, {0x312d, 0x00}, {0x312e, 0x01}, {0x312f, 0x15}, {0x3131, 0x10}, {0x3132, 0x00}, {0x3133, 0x72},
            {0x3134, 0x00}, {0x3137, 0x38}, {0x3138, 0x00}, {0x3139, 0x00}, {0x313a, 0x00}, {0x313d, 0x00}, {0x3140, 0x00}, {0x3220, 0x89},
            {0x3221, 0x00}, {0x3222, 0x54}, {0x3223, 0x00}, {0x3226, 0x8d}, {0x3227, 0x00}, {0x32a9, 0x14}, {0x32aa, 0x00}, {0x32b3, 0x0a},
            {0x32b4, 0x00}, {0x33d6, 0x10}, {0x33d7, 0x0f}, {0x33d8, 0x0e}, {0x33d9, 0x0c}, {0x33da, 0x06},
        }},
        .init_pause = 39,
        .setup =
        {{
            {0x3007, 0x01}, {0x3004, 0x00}, {0x3059, 0x02}, {0x3066, 0x06}, {0x301b, 0x1e}, {0x3015, 0x00}, {0x3016, 0x00}, {0x3018, 0x00},
        }},
        .modes =
        {{
            {{{true, 0x0200, 0}, {false, 0x300d, 0}, {false, 0x3059, 0}, {false, 0x300e, 0}, {false, 0x300f, 0}, {false, 0x3010, 0}}},
            {{{true, 0x0200, 1}, {false, 0x300d, 2}, {false, 0x3059, 2}, {false, 0x300e, 0}, {false, 0x300f, 0}, {false, 0x3010, 0}}},
            {{{true, 0x0200, 3}, {false, 0x300e, 0x23}, {false, 0x300f, 0}, {false, 0x3010, 1}, {false, 0x300d, 5}, {false, 0x3059, 2}}},
            {{{true, 0x0200, 1}, {false, 0x300e, 0x23}, {false, 0x300f, 0}, {false, 0x3010, 1}, {false, 0x300d, 5}, {false, 0x3059, 2}}},
        }},
        .line_periods = {214, 428, 210, 210},
        .frame_lines_extra = 60,
        .binned_frame_lines = 2200,
        .shutter_min = 8,
        .gain_max = 340,
        .black_level_max = 1984,
    };

    // nullptr for a device KickCam does not know.
    constexpr Model const* model_of(uint16_t vendor_id, uint16_t product_id)
    {
        for (Model const* model : {&ALTAIR_178C3})
        {
            if (model->vendor_id == vendor_id and model->product_id == product_id)
            {
                return model;
            }
        }
        return nullptr;
    }
}

#endif
