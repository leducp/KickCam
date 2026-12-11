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

    Step Damping::apply(Step const& policy, double correction)
    {
        if (std::isnan(correction) or settled(correction, policy))
        {
            direction_ = 0;
            reversed_at_ = 0.0;
            return policy;
        }
        int direction = -1;
        if (correction > 1.0)
        {
            direction = 1;
        }
        double const error = std::abs(std::log(correction));
        if (direction_ == direction and error > 1.5 * reversed_at_)
        {
            scale_ = std::min(scale_ * 2.0, 1.0);
        }
        else if (direction_ != 0 and direction_ != direction)
        {
            scale_ = std::max(scale_ / 2.0, 1.0 / 16.0);
            reversed_at_ = error;
        }
        direction_ = direction;
        Step damped = policy;
        damped.rate *= scale_;
        return damped;
    }
}
