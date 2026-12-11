#include "kickcam/processing/Auto.h"

#include <algorithm>
#include <cassert>
#include <cmath>

namespace kickcam::processing
{
    bool Settling::measure_frame()
    {
        if (left_ > 0)
        {
            --left_;
            return false;
        }
        return true;
    }

    void Settling::start()
    {
        left_ = frames;
    }

    Exposure AutoExposure::next(double level, Exposure const& current, Exposure const& min, Exposure const& max) const
    {
        assert(not (level < 0.0) and min.time <= max.time and min.gain <= max.gain);
        Exposure next{std::clamp(current.time, min.time, max.time), std::clamp(current.gain, min.gain, max.gain)};
        double const correction = target / level;
        if (next != current or settled(correction, step))
        {
            return next;
        }
        bool const time_free = next.time * (1.0 + step.tolerance) < max.time;
        if ((correction > 1.0 and time_free) or (correction < 1.0 and next.gain <= min.gain))
        {
            next.time = processing::step(next.time, correction, min.time, max.time, step);
            return next;
        }
        next.gain = processing::step(next.gain, correction, min.gain, max.gain, step);
        // Multiplication never reaches a minimum of 0.
        if (correction < 1.0 and min.gain <= 0.0 and next.gain < min.gain + step.tolerance * (max.gain - min.gain))
        {
            next.gain = min.gain;
        }
        return next;
    }

    result<Tone> AutoTone::next(Statistics const& statistics, Tone const& current) const
    {
        assert(smoothing > 0.0 and smoothing <= 1.0 and black_max < white_min and current.gamma > 0.0f);
        double total = 0.0;
        double luminance = 0.0;
        for (std::size_t bin = 0; bin < BINS; ++bin)
        {
            total += static_cast<double>(statistics.bin_cells[bin]);
            luminance += static_cast<double>(statistics.bin_sums[bin]);
        }
        if (total == 0.0 or statistics.range == 0)
        {
            return make_unexpected(Errc::out_of_range);
        }
        // The level below which a share of the samples falls, spread evenly within its bin.
        auto level_at = [&](double share)
        {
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
        };
        double const black = std::min(level_at(clip), static_cast<double>(black_max));
        double const white = std::max(level_at(1.0 - clip), static_cast<double>(white_min));
        double const mean = luminance / total / statistics.range;
        double const stretched = std::clamp((mean - black) / (white - black), 1e-4, 1.0);
        double const gamma = std::clamp(std::log(stretched) / std::log(mid), double{GAMMA_MIN}, double{GAMMA_MAX});

        Tone next;
        next.black = static_cast<float>(current.black + smoothing * (black - current.black));
        next.white = static_cast<float>(current.white + smoothing * (white - current.white));
        next.gamma = static_cast<float>(std::exp(std::log(current.gamma) + smoothing * (std::log(gamma) - std::log(current.gamma))));
        return next;
    }
}
