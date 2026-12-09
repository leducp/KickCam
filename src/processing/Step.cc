#include "kickcam/processing/Step.h"

#include <algorithm>
#include <cassert>
#include <cmath>

namespace kickcam::processing
{
    bool settled(double correction, Step const& policy)
    {
        return std::abs(correction - 1.0) < policy.tolerance;
    }

    double step(double current, double correction, double min, double max, Step const& policy)
    {
        assert(not (correction < 0.0) and min <= max);
        assert(policy.rate > 0.0 and policy.max_factor >= 1.0 and policy.tolerance >= 0.0);
        if (std::isnan(correction) or settled(correction, policy))
        {
            return current;
        }
        double const factor = std::clamp(std::pow(correction, policy.rate), 1.0 / policy.max_factor, policy.max_factor);
        double base = std::max(current, min);
        if (base <= 0.0)
        {
            base = max / 10000.0;
        }
        return std::clamp(base * factor, min, max);
    }
}
