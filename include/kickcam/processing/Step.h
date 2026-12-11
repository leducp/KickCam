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

    // For a control stepped once per measurement. When its correction changes direction, the rate halves, down to
    // 1/16 of the policy's. While the direction holds, it doubles back, up to the policy's, only for an error half as
    // large again as at the last reversal: a response steeper than the policy assumes, such as a camera applying a
    // gamma, settles instead of oscillating, and so does a target between two increments of an integer control.
    class Damping
    {
    public:
        // The policy with the rate for this correction. Call once per measurement.
        Step apply(Step const& policy, double correction);

    private:
        double scale_{1.0};
        int direction_{0};
        double reversed_at_{0.0}; // |log correction| at the last reversal, 0 once settled
    };
}

#endif
