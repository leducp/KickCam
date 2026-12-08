#ifndef KICKCAM_PROCESSING_AUTO_H
#define KICKCAM_PROCESSING_AUTO_H

#include <array>
#include <cstdint>

#include "kickcam/Error.h"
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

    // Raises exposure time first and gain once the time is within step.tolerance of its maximum. Lowers gain first and
    // time once the gain is at its minimum; a gain stepping into the lowest step.tolerance share of its range drops to
    // the minimum.
    class AutoExposure
    {
    public:
        // Mean level as a fraction of the range. mean_level on Statistics measures linear sensor values, where 0.18 is
        // mid grey; a level measured on display-encoded values needs a higher target, about 110 / 255.
        double target{0.18};
        Step step{.rate = 1.0, .max_factor = 4.0, .tolerance = 0.05};
        uint32_t settle_frames{4};    // frames to skip after a change before measuring again

        // Call once per frame. A false result skips measurement while an adjustment settles.
        bool measure_frame();

        // Returns the exposure to apply after a frame at level, current clamped to [min, max] and moved by one step.
        // Gain is taken as a linear factor: a gain in dB still converges, more slowly. A change starts the settling.
        Exposure update(double level, Exposure const& current, Exposure const& min, Exposure const& max);

    private:
        uint32_t settling_{0};
    };

    class AutoWhiteBalance
    {
    public:
        GreyZones zones{};
        // Damped: the GE134GC's colour correction acts roughly as the square of the gain change.
        Step step{.rate = 0.5, .max_factor = 1.25, .tolerance = 0.02};
        uint32_t settle_frames{4};

        // Call once per frame. A false result skips measurement while an adjustment settles.
        bool measure_frame();

        // Returns grey_world(statistics, gains, zones): factors to apply to gains through step, for instance with
        // kickcam::step_white_balance. Gains are those statistics do not include yet: ones for a frame the camera
        // balanced, the software gains for a raw frame. A factor beyond step.tolerance starts the settling.
        result<std::array<float, 3>> update(Statistics const& statistics, std::array<float, 3> const& gains);

    private:
        uint32_t settling_{0};
    };
}

#endif
