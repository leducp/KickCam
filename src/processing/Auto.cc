#include "kickcam/processing/Auto.h"

#include <algorithm>
#include <cassert>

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
}
