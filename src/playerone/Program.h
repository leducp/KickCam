#ifndef KICKCAM_PLAYERONE_PROGRAM_H
#define KICKCAM_PLAYERONE_PROGRAM_H

#include "kickcam/Error.h"
#include "playerone/Model.h"
#include "playerone/Requests.h"
#include "playerone/Settings.h"

// The camera's write sequences, in the order the camera expects them.
namespace kickcam::playerone
{
    // Resets the controller and wakes the sensor once; the camera is then stopped.
    result<void> wake(Requests& requests, Model const& model);

    // Mode table, geometry, black level, exposure, gain and white balance. Only while stopped.
    result<void> apply(Requests& requests, Model const& model, Settings const& settings);

    result<void> write_gain(Requests& requests, Model const& model, uint32_t gain);
    result<void> write_black_level(Requests& requests, Model const& model, Settings const& settings);
    result<void> write_balance(Requests& requests, Settings const& settings);

    // Enables the stream and wakes the sensor: go() may follow about 30 ms later.
    result<void> arm(Requests& requests);

    // The camera starts exposing and sends frames.
    result<void> go(Requests& requests);

    // A frame being sent is cut short.
    result<void> halt(Requests& requests);

    // The writes of a host-timed exposure, from t0 = go(): step 0 at t0 + 3 ms, 1 at t0 + 105 ms, 2 (the sensor
    // wakes) at t0 + exposure - 1.08 s, 3 (the exposure ends) at t0 + exposure.
    constexpr int LONG_STEPS = 4;
    result<void> long_step(Requests& requests, int step);

    // When the camera closes.
    result<void> rest(Requests& requests);
}

#endif
