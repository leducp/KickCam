#ifndef KICKCAM_TOUPTEK_PROGRAM_H
#define KICKCAM_TOUPTEK_PROGRAM_H

#include <string>

#include "kickcam/Error.h"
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

    // A start up to the last request, armed: the frame count is 0.
    result<void> prepare(Requests& requests, Model const& model, Settings const& settings);

    // The last request of a start. The camera may then send data left from an earlier stream, but no frame.
    result<void> run(Requests& requests);

    // Once running, the camera sends 4 bytes, then that many frames, or frames until stopped with CONTINUOUS.
    result<void> trigger(Requests& requests, uint16_t frames);

    // A frame being sent is cut short.
    result<void> halt(Requests& requests);

    result<void> write_exposure(Requests& requests, Model const& model, Settings const& settings);
    result<void> write_gain(Requests& requests, uint32_t gain);
    result<void> write_black_level(Requests& requests, Model const& model, Settings const& settings);
}

#endif
