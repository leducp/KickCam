#ifndef KICKCAM_PLAYERONE_PROGRAM_H
#define KICKCAM_PLAYERONE_PROGRAM_H

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "playerone/Model.h"
#include "playerone/VendorRequests.h"
#include "playerone/Settings.h"

namespace kickcam::playerone
{
    // Resets the controller and powers the sensor. Call wake() POWER_UP_PAUSE later.
    constexpr milliseconds POWER_UP_PAUSE{5};
    result<void> power_up(VendorRequests& requests, Model const& model);

    // Wakes the powered sensor once; the camera is then stopped.
    result<void> wake(VendorRequests& requests);

    // Change mode, geometry, black level, exposure, gain and white balance here only while stopped.
    result<void> apply(VendorRequests& requests, Model const& model, Settings const& settings);

    result<void> write_gain(VendorRequests& requests, Model const& model, uint32_t gain);
    result<void> write_exposure(VendorRequests& requests, Model const& model, Settings const& settings);
    result<void> write_black_level(VendorRequests& requests, Model const& model, Settings const& settings);
    result<void> write_balance(VendorRequests& requests, Settings const& settings);

    // Wait about 30 ms after waking the Saturn-C SQR sensor before go().
    result<void> arm(VendorRequests& requests);

    result<void> go(VendorRequests& requests);

    // A frame being sent is cut short.
    result<void> halt(VendorRequests& requests);

    // From go(), phases 0 and 1 are due at 3 and 105 ms. Wake the sensor at exposure - 1.08 s and end the exposure at
    // exposure.
    constexpr int LONG_STEPS = 4;
    result<void> long_step(VendorRequests& requests, int step);

    result<void> rest(VendorRequests& requests);
}

#endif
