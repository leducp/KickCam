#ifndef KICKCAM_PROCESSING_STEP_H
#define KICKCAM_PROCESSING_STEP_H

namespace kickcam::processing
{
    struct Step
    {
        double rate{1.0};       // fraction of the correction in log space (1 for a full step, 0.5 for half)
        double max_factor{4.0}; // maximum factor to multiply or divide by, at least 1
        double tolerance{0.05}; // leave the value unchanged within this distance of 1
    };

    // True for a correction within policy.tolerance of 1.
    bool settled(double correction, Step const& policy);

    // Applies correction raised to policy.rate, bounded by [1/max_factor, max_factor]. Starts at the greater of current
    // and min, or max / 10000 if that is nonpositive. Clamps the result to [min, max]. Infinite correction takes the
    // largest step. Within tolerance or for a NaN correction, returns current unchanged.
    double step(double current, double correction, double min, double max, Step const& policy);
}

#endif
