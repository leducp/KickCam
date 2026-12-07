#include <zlib.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <initializer_list>
#include <format>

#include "kickcam/bytes.h"
#include "realsense/Monitor.h"
#include "realsense/Tables.h"

namespace kickcam::realsense
{
    namespace
    {
        constexpr std::size_t HEADER_SIZE = 16;

        // The coefficients table: baseline, then one {fx, fy, ppx, ppy} per resolution slot.
        constexpr std::size_t BASELINE = 160;
        constexpr std::size_t RECTIFIED = 256;

        struct Slot
        {
            uint32_t width;
            uint32_t height;
        };

        // 0x0: reserved slots.
        constexpr std::array<Slot, 16> SLOTS
        {{
            {1920, 1080}, {1280, 720}, {640, 480}, {848, 480}, {640, 360}, {424, 240}, {320, 240}, {480, 270},
            {1280, 800}, {960, 540}, {0, 0}, {0, 0}, {640, 400}, {576, 576}, {720, 720}, {1152, 1152},
        }};

        // The colour table.
        constexpr std::size_t INTRINSIC = 16;
        constexpr std::size_t DISTORTION = 52;
        constexpr std::size_t CALIBRATION_SIZE = 144;
        constexpr std::size_t ROTATION = 184;
        constexpr std::size_t TRANSLATION = 220;

        bool finite(std::span<float const> values)
        {
            return std::ranges::all_of(values, [](float value) { return std::isfinite(value); });
        }

        bool finite(std::initializer_list<float> values)
        {
            return finite(std::span<float const>{values.begin(), values.size()});
        }

        float float_at(std::span<uint8_t const> table, std::size_t offset)
        {
            return std::bit_cast<float>(load<std::endian::little, uint32_t>(&table[offset]));
        }

        // The table's bytes, header included, once its header and CRC check out.
        result<std::span<uint8_t const>> checked(std::span<uint8_t const> table, uint16_t type, std::size_t needed)
        {
            if (table.size() < HEADER_SIZE or load<std::endian::little, uint16_t>(&table[2]) != type)
            {
                return make_unexpected(Errc::protocol_error);
            }
            uint32_t const size = load<std::endian::little, uint32_t>(&table[4]);
            if (HEADER_SIZE + size > table.size() or HEADER_SIZE + size < needed)
            {
                return make_unexpected(Errc::protocol_error);
            }
            std::span<uint8_t const> const body = table.subspan(HEADER_SIZE, size);
            if (::crc32(0, body.data(), static_cast<uInt>(body.size())) != load<std::endian::little, uint32_t>(&table[12]))
            {
                return make_unexpected(Errc::protocol_error);
            }
            return table.first(HEADER_SIZE + size);
        }
    }

    result<DepthTable> parse_depth(std::span<uint8_t const> table)
    {
        auto valid = checked(table, COEFFICIENTS_TABLE, RECTIFIED + 16 * SLOTS.size());
        if (not valid)
        {
            return std::unexpected(valid.error());
        }
        DepthTable depth{float_at(*valid, BASELINE), {}};
        if (not std::isfinite(depth.baseline) or depth.baseline == 0.0f)
        {
            return make_unexpected(Errc::protocol_error);
        }
        for (std::size_t i = 0; i < SLOTS.size(); ++i)
        {
            std::size_t const offset = RECTIFIED + 16 * i;
            Intrinsics const mode{SLOTS[i].width, SLOTS[i].height, float_at(*valid, offset), float_at(*valid, offset + 4),
                                  float_at(*valid, offset + 8), float_at(*valid, offset + 12), {}};
            // D455 firmware 5.17: the 576x576 slot holds other bytes, which read as a tiny float.
            if (mode.width != 0 and mode.fx >= 1.0f and mode.fy >= 1.0f and finite({mode.fx, mode.fy, mode.ppx, mode.ppy}))
            {
                depth.modes.push_back(mode);
            }
        }
        // 848x100 is the middle of 848x480; 256x144, the middle of 1920x1080 at full scale.
        std::vector<Intrinsics> derived;
        for (Intrinsics const& mode : depth.modes)
        {
            if (mode.width == 848 and mode.height == 480)
            {
                derived.push_back({848, 100, mode.fx, mode.fy, mode.ppx, mode.ppy - 190.0f, {}});
            }
            if (mode.width == 1920 and mode.height == 1080)
            {
                derived.push_back({256, 144, mode.fx, mode.fy, mode.ppx - 832.0f, mode.ppy - 468.0f, {}});
            }
        }
        depth.modes.insert(depth.modes.end(), derived.begin(), derived.end());
        return depth;
    }

    result<ColorTable> parse_color(std::span<uint8_t const> table)
    {
        auto valid = checked(table, COLOR_TABLE, TRANSLATION + 12);
        if (not valid)
        {
            return std::unexpected(valid.error());
        }
        ColorTable color{};
        for (std::size_t i = 0; i < color.intrinsic.size(); ++i)
        {
            color.intrinsic[i] = float_at(*valid, INTRINSIC + 4 * i);
        }
        for (std::size_t i = 0; i < color.distortion.size(); ++i)
        {
            color.distortion[i] = float_at(*valid, DISTORTION + 4 * i);
        }
        color.width = load<std::endian::little, uint16_t>(&(*valid)[CALIBRATION_SIZE]);
        color.height = load<std::endian::little, uint16_t>(&(*valid)[CALIBRATION_SIZE + 2]);
        // As librealsense reads them: the rotation stored column by column, the translation in mm with the opposite sign.
        for (std::size_t row = 0; row < 3; ++row)
        {
            for (std::size_t column = 0; column < 3; ++column)
            {
                color.depth_to_color.rotation[3 * row + column] = float_at(*valid, ROTATION + 4 * (3 * column + row));
            }
            color.depth_to_color.translation[row] = -0.001f * float_at(*valid, TRANSLATION + 4 * row);
        }
        if (color.width == 0 or color.height == 0 or not (color.intrinsic[0] > 0.0f and color.intrinsic[4] > 0.0f)
            or not finite(color.intrinsic) or not finite(color.distortion) or not finite(color.depth_to_color.rotation)
            or not finite(color.depth_to_color.translation))
        {
            return make_unexpected(Errc::protocol_error);
        }
        return color;
    }

    Intrinsics color_intrinsics(ColorTable const& table, uint32_t width, uint32_t height)
    {
        float fx = table.intrinsic[0];
        float fy = table.intrinsic[4];
        float ppx = table.intrinsic[2];
        float ppy = table.intrinsic[5];
        float const calibration = static_cast<float>(table.height) / static_cast<float>(table.width);
        float const mode = static_cast<float>(height) / static_cast<float>(width);
        if (mode < calibration)
        {
            fy *= calibration / mode;
            ppy *= calibration / mode;
        }
        else
        {
            fx *= mode / calibration;
            ppx *= mode / calibration;
        }
        float const half_width = static_cast<float>(width) / 2.0f;
        float const half_height = static_cast<float>(height) / 2.0f;
        return Intrinsics{width, height, fx * half_width, fy * half_height, (1.0f + ppx) * half_width, (1.0f + ppy) * half_height,
                          table.distortion};
    }

    result<std::string> firmware_of(std::span<uint8_t const> gvd)
    {
        constexpr std::size_t VERSION = 12;
        if (gvd.size() < VERSION + 4)
        {
            return make_unexpected(Errc::protocol_error);
        }
        return std::format("{}.{}.{}.{}", gvd[VERSION + 3], gvd[VERSION + 2], gvd[VERSION + 1], gvd[VERSION]);
    }

    result<bool> advanced_mode(std::span<uint8_t const> uamg)
    {
        if (uamg.empty())
        {
            return make_unexpected(Errc::protocol_error);
        }
        return uamg[0] != 0;
    }

    result<float> depth_units(std::span<uint8_t const> depth_table)
    {
        if (depth_table.size() < 4)
        {
            return make_unexpected(Errc::protocol_error);
        }
        uint32_t const micrometres = load<std::endian::little, uint32_t>(depth_table.data());
        if (micrometres == 0)
        {
            return make_unexpected(Errc::protocol_error);
        }
        return static_cast<float>(micrometres) * 1e-6f;
    }
}
