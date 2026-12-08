#ifndef KICKCAM_UVC_BACKEND_H
#define KICKCAM_UVC_BACKEND_H

#include <cstddef>
#include <cstdint>

#include "kickcam/Error.h"
#include "uvc/Model.h"

namespace kickcam::uvc
{
    struct Mode
    {
        uint32_t native;
        uint32_t width;
        uint32_t height;
        Interval interval;
    };

    // Control indices match the model. Registers maps errno values to Errc.
    class Controls
    {
    public:
        virtual ~Controls() = default;

        virtual result<int64_t> get_control(std::size_t index) = 0;
        virtual result<void> set_control(std::size_t index, int64_t value) = 0;

        // True while the control is inactive, as when its auto mode is on, or grabbed by another setting.
        virtual result<bool> control_locked(std::size_t index) = 0;
    };

    class Backend : public Controls
    {
    public:
        virtual result<Mode> mode() = 0;

        // Registers calls it only while not acquiring.
        virtual result<void> set_mode(Mode const& mode) = 0;

        virtual result<uint32_t> payload_size() = 0;

        virtual result<void> start() = 0;
        virtual result<void> stop() = 0;
        virtual bool acquiring() const = 0;
    };
}

#endif
