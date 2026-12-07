#include "kickcam/processing/Statistics.h"

#include <algorithm>
#include <cassert>
#include <cmath>

#include "kickcam/processing/Format.h"

namespace kickcam::processing
{
    namespace
    {
        constexpr uint32_t STEP = 4; // cells
        constexpr double DARK = 0.02;
        constexpr double SATURATED = 0.95;
    }

    result<void> accumulate(Frame const& frame, float black, float white, uint32_t first, uint32_t last,
                            Statistics& statistics)
    {
        assert(first <= last and last <= frame.height);
        assert(black >= 0.0f and black < white and white <= 1.0f);

        auto format = image_format(frame);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        if (format->layout != Layout::bayer)
        {
            return make_unexpected(Errc::not_implemented);
        }
        double const full = full_scale(format->depth);
        uint32_t const low = static_cast<uint32_t>(std::lround(black * full));
        uint32_t const high = static_cast<uint32_t>(std::lround(white * full));
        uint32_t const range = std::max(high - low, 1u);
        assert(statistics.range == 0 or statistics.range == range);
        statistics.range = range;
        uint32_t const dark = static_cast<uint32_t>(DARK * range);
        uint32_t const saturated = static_cast<uint32_t>(SATURATED * range);

        std::size_t const stride = line_bytes(*format, frame.width) + frame.padding_x;
        uint32_t const columns = frame.width / 2;
        uint32_t const rows = frame.height / 2;
        std::size_t const red = static_cast<std::size_t>(2 * format->red_y + format->red_x);
        std::size_t const blue = 3 - red;
        std::size_t const green = red ^ 1;
        // The first cell on the sampling grid whose top row is at or after `first`.
        uint32_t row = (first + 1) / 2;
        row = (row + STEP - 1) / STEP * STEP;
        for (; row < rows and 2 * row < last; row += STEP)
        {
            uint8_t const* top = frame.buffer.data() + 2 * std::size_t{row} * stride;
            std::size_t const zone_row = std::size_t{row} * ZONES / rows * ZONES;
            for (uint32_t column = 0; column < columns; column += STEP)
            {
                // Top left, top right, bottom left, bottom right, above black and clamped to the range.
                std::array<uint16_t, 4> cell;
                std::size_t const offset = line_bytes(*format, 2 * column);
                unpack(format->depth, top + offset, 2, cell.data());
                unpack(format->depth, top + stride + offset, 2, cell.data() + 2);
                for (uint16_t& sample : cell)
                {
                    sample = static_cast<uint16_t>(std::clamp<uint32_t>(sample, low, high) - low);
                }
                uint32_t const r = cell[red];
                uint32_t const g = (cell[green] + cell[green ^ 3] + 1) / 2;
                uint32_t const b = cell[blue];
                statistics.level += (r + 2 * g + b + 2) / 4;
                ++statistics.sampled;
                if (g < dark or *std::ranges::max_element(cell) > saturated)
                {
                    continue;
                }
                std::size_t const zone = zone_row + std::size_t{column} * ZONES / columns;
                statistics.sums[zone][0] += r;
                statistics.sums[zone][1] += g;
                statistics.sums[zone][2] += b;
                ++statistics.cells[zone];
            }
        }
        return {};
    }

    result<std::array<float, 3>> grey_world(Statistics const& statistics)
    {
        std::array<double, 3> sums{};
        for (std::array<uint64_t, 3> const& zone : statistics.sums)
        {
            for (std::size_t channel = 0; channel < sums.size(); ++channel)
            {
                sums[channel] += static_cast<double>(zone[channel]);
            }
        }
        if (sums[0] == 0.0 or sums[2] == 0.0)
        {
            return make_unexpected(Errc::out_of_range);
        }
        return std::array<float, 3>{static_cast<float>(sums[1] / sums[0]), 1.0f, static_cast<float>(sums[1] / sums[2])};
    }

    result<double> mean_level(Statistics const& statistics)
    {
        if (statistics.sampled == 0)
        {
            return make_unexpected(Errc::out_of_range);
        }
        return static_cast<double>(statistics.level) / statistics.sampled / statistics.range;
    }
}
