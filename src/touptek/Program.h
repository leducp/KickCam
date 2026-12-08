#ifndef KICKCAM_TOUPTEK_PROGRAM_H
#define KICKCAM_TOUPTEK_PROGRAM_H

#include <string>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "touptek/Model.h"
#include "touptek/VendorRequests.h"
#include "touptek/Settings.h"

namespace kickcam::touptek
{
    // Announces the key and resets the camera. Call awake() WAKE_PAUSE later.
    result<void> wake(VendorRequests& requests);

    // The Altair 178C3 vendor software pauses here. The minimum delay is unknown.
    constexpr milliseconds WAKE_PAUSE{100};

    // Returns Errc::protocol_error if the identity register indicates the camera rejected the key after reset.
    result<void> awake(VendorRequests& requests);

    result<std::string> read_serial(VendorRequests& requests);

    constexpr uint16_t CONTINUOUS = 0xffff;

    // Stop runs halt through stop. Start runs begin through run after any required stop. Wait pause_before(step)
    // between steps.
    enum class Step : uint8_t
    {
        halt,     // a frame being sent is cut short
        stop,
        begin,
        arm,
        init,     // the model's init table, up to its pause
        table,    // the rest of the init table
        mode,     // mode, window and exposure; the sensor leaves standby
        settings, // armed: the frame count is 0
        run,      // the camera may then send data left from an earlier stream, but no frame
    };

    milliseconds pause_before(Step step);

    result<void> write_step(VendorRequests& requests, Model const& model, Settings const& settings, Step step);

    // Each Altair 178C3 trigger sends four bytes, then the requested frames. CONTINUOUS runs until stopped.
    result<void> trigger(VendorRequests& requests, uint16_t frames);

    result<void> write_exposure(VendorRequests& requests, Model const& model, Settings const& settings);
    result<void> write_gain(VendorRequests& requests, uint32_t gain);
    result<void> write_black_level(VendorRequests& requests, Model const& model, Settings const& settings);
}

#endif
