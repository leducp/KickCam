#ifndef KICKCAM_PROCESSING_AUTO_H
#define KICKCAM_PROCESSING_AUTO_H

#include <array>
#include <cstdint>

#include "kickcam/processing/Settings.h"
#include "kickcam/processing/Statistics.h"
#include "kickcam/processing/Step.h"

namespace kickcam::processing
{
    struct Exposure
    {
        double time{0.0};
        double gain{0.0};

        bool operator==(Exposure const&) const = default;
    };

    class Settling
    {
    public:
        uint32_t frames{4}; // frames to skip after a change before measuring again

        // Call once per frame. A false result skips measurement while an adjustment settles.
        bool measure_frame();

        // Call after a change is applied.
        void start();

    private:
        uint32_t left_{0};
    };

    // next() raises exposure time first and gain once the time is within step.tolerance of its maximum. It lowers gain
    // first and time once the gain is at its minimum; with a minimum of zero or below, a gain stepping into the lowest
    // step.tolerance share of its range drops to the minimum.
    struct AutoExposure
    {
        // Mean level as a fraction of the range. mean_level on Statistics measures linear sensor values, where 0.18 is
        // mid grey; a level measured on display-encoded values needs a higher target, about 110 / 255.
        double target{0.18};
        Step step{.rate = 1.0, .max_factor = 4.0, .tolerance = 0.05};
        Settling settling;
        Damping damping; // kickcam::step_exposure damps step with it

        // Returns the exposure to apply after a frame at level, current clamped to [min, max] and moved by one step.
        // Gain is a linear factor: pass a gain in dB as 10^(dB / 20).
        Exposure next(double level, Exposure const& current, Exposure const& min, Exposure const& max) const;
    };

    // Measure with grey_world(statistics, gains, zones) and apply the factors through step, for instance with
    // kickcam::step_white_balance.
    struct AutoWhiteBalance
    {
        GreyZones zones{};
        // Damped: the GE134GC's colour correction acts roughly as the square of the gain change, and its Gamma squares
        // that again.
        Step step{.rate = 0.5, .max_factor = 1.25, .tolerance = 0.02};
        Settling settling;
        std::array<Damping, 3> damping{}; // red, green, blue: kickcam::step_white_balance damps step with them
    };

    // Black and white points and gamma, as Settings takes them.
    struct Tone
    {
        float black{0.0f};
        float white{1.0f};
        float gamma{1.0f};

        bool operator==(Tone const&) const = default;
    };

    // Stretches a frame's luminance for display, within limits. Measure the raw frame with accumulate(frame, 0.0f,
    // 1.0f, ...): the measurement does not depend on the tone applied, so steps need no settling.
    struct AutoTone
    {
        double clip{0.002}; // share of the samples left below black, and above white
        float black_max{0.1f};
        float white_min{0.5f};
        double mid{0.18};      // where the gamma brings the log average between black and white
        double smoothing{0.25}; // share of the way to the measured tone taken per frame, 1 to jump

        // Gamma within [1, GAMMA_MAX]: it lifts the mid-tones of a dark frame and never darkens, since white already
        // places the highlights and a bright area would darken the subject. Returns out_of_range without samples.
        result<Tone> next(Statistics const& statistics, Tone const& current) const;
    };
}

#endif
