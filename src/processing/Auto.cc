#include "kickcam/processing/Auto.h"

#include <algorithm>
#include <cassert>
#include <cmath>

namespace kickcam::processing
{
    bool AutoExposure::measure_frame()
    {
        if (settling_ > 0)
        {
            --settling_;
            return false;
        }
        return true;
    }

    Exposure AutoExposure::update(double level, Exposure const& current, Exposure const& min, Exposure const& max)
    {
        assert(not (level < 0.0) and min.time <= max.time and min.gain <= max.gain);
        Exposure next{std::clamp(current.time, min.time, max.time), std::clamp(current.gain, min.gain, max.gain)};
        double const correction = target / level;
        if (next == current and std::abs(correction - 1.0) >= step.tolerance)
        {
            bool const time_free = next.time * (1.0 + step.tolerance) < max.time;
            if ((correction > 1.0 and time_free) or (correction < 1.0 and next.gain <= min.gain))
            {
                next.time = processing::step(next.time, correction, min.time, max.time, step);
            }
            else
            {
                next.gain = processing::step(next.gain, correction, min.gain, max.gain, step);
                // A gain in dB never reaches a minimum of 0 by multiplication.
                if (correction < 1.0 and next.gain < min.gain + step.tolerance * (max.gain - min.gain))
                {
                    next.gain = min.gain;
                }
            }
        }
        if (next != current)
        {
            settling_ = settle_frames;
        }
        return next;
    }

    bool AutoWhiteBalance::measure_frame()
    {
        if (settling_ > 0)
        {
            --settling_;
            return false;
        }
        return true;
    }

    result<std::array<float, 3>> AutoWhiteBalance::update(Statistics const& statistics, std::array<float, 3> const& gains)
    {
        auto factors = grey_world(statistics, gains, zones);
        if (factors and std::ranges::any_of(*factors, [&](float factor) { return std::abs(factor - 1.0) >= step.tolerance; }))
        {
            settling_ = settle_frames;
        }
        return factors;
    }
}
