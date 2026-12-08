#ifndef KICKCAM_PLAYERONE_PROGRAM_H
#define KICKCAM_PLAYERONE_PROGRAM_H

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "playerone/Model.h"
#include "playerone/Requests.h"
#include "playerone/Settings.h"

namespace kickcam::playerone
{
    // Resets the controller and powers the sensor. Call wake() POWER_UP_PAUSE later.
    constexpr milliseconds POWER_UP_PAUSE{5};
    result<void> power_up(Requests& requests, Model const& model);

    // Wakes the powered sensor once; the camera is then stopped.
    result<void> wake(Requests& requests);

    // Change mode, geometry, black level, exposure, gain and white balance here only while stopped.
    result<void> apply(Requests& requests, Model const& model, Settings const& settings);

    result<void> write_gain(Requests& requests, Model const& model, uint32_t gain);
    result<void> write_black_level(Requests& requests, Model const& model, Settings const& settings);
    result<void> write_balance(Requests& requests, Settings const& settings);

    // Wait about 30 ms after waking the Saturn-C SQR sensor before go().
    result<void> arm(Requests& requests);

    result<void> go(Requests& requests);

    // A frame being sent is cut short.
    result<void> halt(Requests& requests);

    // From go(), phases 0 and 1 are due at 3 and 105 ms. Wake the sensor at exposure - 1.08 s and end the exposure at
    // exposure.
    constexpr int LONG_STEPS = 4;
    result<void> long_step(Requests& requests, int step);

    result<void> rest(Requests& requests);
}

#endif
