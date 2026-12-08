#ifndef KICKCAM_TOUPTEK_PROGRAM_H
#define KICKCAM_TOUPTEK_PROGRAM_H

#include <string>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "touptek/Model.h"
#include "touptek/Requests.h"
#include "touptek/Settings.h"

// The camera's write sequences, in the order the camera expects them.
namespace kickcam::touptek
{
    // Announces the key and resets the controller. Fails with Errc::protocol_error when the camera then reads its
    // identity register as a camera that did not take the key does.
    result<void> wake(Requests& requests);

    // The serial number, from the EEPROM.
    result<std::string> read_serial(Requests& requests);

    constexpr uint16_t CONTINUOUS = 0xffff;

    // The requests of a stop, then of a start, in the camera's order. A stop runs halt and stop; a start runs begin to
    // run, after a stop unless the camera is stopped. Each step follows the previous one after pause_before(step).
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

    result<void> write_step(Requests& requests, Model const& model, Settings const& settings, Step step);

    // Once running, the camera sends 4 bytes, then that many frames, or frames until stopped with CONTINUOUS.
    result<void> trigger(Requests& requests, uint16_t frames);

    result<void> write_exposure(Requests& requests, Model const& model, Settings const& settings);
    result<void> write_gain(Requests& requests, uint32_t gain);
    result<void> write_black_level(Requests& requests, Model const& model, Settings const& settings);
}

#endif
