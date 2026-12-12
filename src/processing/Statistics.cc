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

        void add(std::array<uint64_t, 3> const& zone, std::array<double, 3>& sums)
        {
            for (std::size_t channel = 0; channel < sums.size(); ++channel)
            {
                sums[channel] += static_cast<double>(zone[channel]);
            }
        }

        void count(uint32_t luminance, Statistics& statistics)
        {
            std::size_t const bin = std::size_t{luminance} * BINS / (statistics.range + 1);
            statistics.bin_sums[bin] += luminance;
            ++statistics.bin_cells[bin];
        }

        // One pixel in 2 * STEP along each axis, the first of a YUV pair and of a packing group.
        void count_pixels(Frame const& frame, Format format, uint32_t low, uint32_t high, uint32_t first, uint32_t last,
                          Statistics& statistics)
        {
            std::size_t channels = 1;
            if (format.layout == Layout::rgb or format.layout == Layout::bgr)
            {
                channels = 3;
            }
            else if (format.layout == Layout::yuyv or format.layout == Layout::uyvy)
            {
                channels = 2;
            }
            std::size_t const stride = line_bytes(format, frame.width) + frame.padding_x;
            for (uint32_t y = (first + 2 * STEP - 1) / (2 * STEP) * (2 * STEP); y < last; y += 2 * STEP)
            {
                uint8_t const* const line = frame.buffer.data() + y * stride;
                for (uint32_t x = 0; x < frame.width; x += 2 * STEP)
                {
                    std::array<uint16_t, 3> pixel{};
                    unpack(format.depth, line + line_bytes(format, x), channels, pixel.data());
                    for (uint16_t& sample : pixel)
                    {
                        sample = static_cast<uint16_t>(std::clamp<uint32_t>(sample, low, high) - low);
                    }
                    uint32_t luminance = pixel[0];
                    if (channels == 3)
                    {
                        luminance = (pixel[0] + 2u * pixel[1] + pixel[2] + 2u) / 4u;
                    }
                    else if (format.layout == Layout::uyvy)
                    {
                        luminance = pixel[1];
                    }
                    count(luminance, statistics);
                }
            }
        }

        result<std::array<float, 3>> balance(std::array<double, 3> const& sums, std::array<float, 3> const& gains)
        {
            if (sums[0] == 0.0 or sums[2] == 0.0)
            {
                return make_unexpected(Errc::out_of_range);
            }
            double const green = gains[1] * sums[1];
            return std::array<float, 3>{static_cast<float>(green / (gains[0] * sums[0])), 1.0f,
                                        static_cast<float>(green / (gains[2] * sums[2]))};
        }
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
        if (format->layout == Layout::depth or format->layout == Layout::jpeg)
        {
            return make_unexpected(Errc::not_implemented);
        }
        double const full = full_scale(format->depth);
        uint32_t const low = static_cast<uint32_t>(std::lround(black * full));
        uint32_t const high = static_cast<uint32_t>(std::lround(white * full));
        uint32_t const range = std::max(high - low, 1u);
        assert(statistics.range == 0 or statistics.range == range);
        statistics.range = range;
        if (format->layout != Layout::bayer)
        {
            count_pixels(frame, *format, low, high, first, last, statistics);
            return {};
        }

        std::size_t const stride = line_bytes(*format, frame.width) + frame.padding_x;
        uint32_t const columns = frame.width / 2;
        uint32_t const rows = frame.height / 2;
        std::size_t const red = static_cast<std::size_t>(2 * format->red_y + format->red_x);
        std::size_t const blue = 3 - red;
        std::size_t const green = red ^ 1;
        uint32_t row = (first + 1) / 2;
        row = (row + STEP - 1) / STEP * STEP;
        for (; row < rows and 2 * row < last; row += STEP)
        {
            uint8_t const* top = frame.buffer.data() + 2 * std::size_t{row} * stride;
            std::size_t const zone_row = std::size_t{row} * ZONES / rows * ZONES;
            for (uint32_t column = 0; column < columns; column += STEP)
            {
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
                count((r + 2 * g + b + 2) / 4, statistics);
                if (50 * g < range or 20 * uint32_t{*std::ranges::max_element(cell)} > 19 * range)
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
            add(zone, sums);
        }
        return balance(sums, {1.0f, 1.0f, 1.0f});
    }

    result<std::array<float, 3>> grey_world(Statistics const& statistics, std::array<float, 3> const& gains,
                                            GreyZones const& zones)
    {
        if (not std::ranges::all_of(gains, [](float gain) { return gain > 0.0f; }))
        {
            return make_unexpected(Errc::out_of_range);
        }
        std::array<double, 3> all{};
        std::array<double, 3> grey{};
        std::size_t usable = 0;
        std::size_t greys = 0;
        for (std::array<uint64_t, 3> const& zone : statistics.sums)
        {
            add(zone, all);
            if (zone[0] == 0 or zone[2] == 0)
            {
                continue;
            }
            ++usable;
            double const green = gains[1] * static_cast<double>(zone[1]);
            double const red = std::log(gains[0] * static_cast<double>(zone[0]) / green);
            double const blue = std::log(gains[2] * static_cast<double>(zone[2]) / green);
            if (std::abs(red) < zones.tint and std::abs(blue) < zones.tint)
            {
                ++greys;
                add(zone, grey);
            }
        }
        if (greys > 0 and static_cast<double>(greys) >= zones.share * static_cast<double>(usable))
        {
            return balance(grey, gains);
        }
        return balance(all, gains);
    }

    result<double> mean_level(Statistics const& statistics, double highlights)
    {
        assert(highlights >= 0.0 and highlights < 1.0);
        uint64_t sampled = 0;
        for (uint64_t cells : statistics.bin_cells)
        {
            sampled += cells;
        }
        if (sampled == 0)
        {
            return make_unexpected(Errc::out_of_range);
        }
        double drop = highlights * static_cast<double>(sampled);
        double sum = 0.0;
        double kept = 0.0;
        for (std::size_t bin = BINS; bin-- > 0;)
        {
            double const cells = static_cast<double>(statistics.bin_cells[bin]);
            if (cells == 0.0)
            {
                continue;
            }
            double const dropped = std::min(drop, cells);
            drop -= dropped;
            sum += static_cast<double>(statistics.bin_sums[bin]) * (cells - dropped) / cells;
            kept += cells - dropped;
        }
        return sum / kept / statistics.range;
    }

    result<double> level_at(Statistics const& statistics, double share)
    {
        double total = 0.0;
        for (uint64_t cells : statistics.bin_cells)
        {
            total += static_cast<double>(cells);
        }
        if (total == 0.0)
        {
            return make_unexpected(Errc::out_of_range);
        }
        double const wanted = share * total;
        double seen = 0.0;
        for (std::size_t bin = 0; bin < BINS; ++bin)
        {
            double const cells = static_cast<double>(statistics.bin_cells[bin]);
            if (cells > 0.0 and seen + cells >= wanted)
            {
                return (static_cast<double>(bin) + (wanted - seen) / cells) / BINS;
            }
            seen += cells;
        }
        return 1.0;
    }
}
