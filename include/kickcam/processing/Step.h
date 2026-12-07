#ifndef KICKCAM_PROCESSING_STEP_H
#define KICKCAM_PROCESSING_STEP_H

namespace kickcam::processing
{
    // How a control converges, step after step: the caller's policy.
    struct Step
    {
        double rate{1.0};       // the share of the correction a step applies, in log terms: 1 reaches it, 0.5 goes halfway
        double max_factor{4.0}; // the most a step multiplies or divides the value by, at least 1
        double tolerance{0.05}; // a correction within this of 1 leaves the value
    };

    // `current` multiplied by `correction`, the factor that would reach the target (as target / mean_level for an
    // exposure, or a grey_world gain), raised to policy.rate, bounded by policy.max_factor, then clamped to
    // [min, max]. A value at 0 steps from max / 10000, so it moves. An infinite correction, from a black frame, steps
    // by policy.max_factor.
    double step(double current, double correction, double min, double max, Step const& policy);
}

#endif
