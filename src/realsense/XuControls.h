#ifndef KICKCAM_REALSENSE_XU_CONTROLS_H
#define KICKCAM_REALSENSE_XU_CONTROLS_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "realsense/Xu.h"
#include "uvc/Backend.h"
#include "uvc/Model.h"

namespace kickcam::realsense
{
    struct Feature;

    class XuControls final : public uvc::Controls
    {
    public:
        // Keep controls with matching GET_INFO and GET_LEN. Missing controls are skipped. Other errors stop the probe
        // and reach probed().
        XuControls(Xu& xu);

        // Fails with what stopped the probe, Errc::device_lost when the device is gone.
        result<void> probed() const;

        std::vector<uvc::Control> const& controls() const;

        // Fail with Errc::busy at once while the device applies a value.
        result<int64_t> get_control(std::size_t index) override;
        // Sends the value and reads it back. Errc::busy: the device still applies it, and the same call again only reads
        // it back. Errc::locked: the device kept another value.
        result<void> set_control(std::size_t index, int64_t value) override;

        // When the device should answer again after the last value sent.
        steady_clock::time_point ready_at() const;

        // Laser power is locked while the emitter is off, exposure time while auto exposure is on.
        result<bool> control_locked(std::size_t index) override;

    private:
        result<int64_t> read(uint8_t selector, uint16_t size, uint8_t request);
        // The index of the control on selector, or controls().size() when the device lacks it.
        std::size_t find(uint8_t selector) const;

        struct Sent
        {
            std::size_t index;
            int64_t value;
        };

        Xu& xu_;
        std::error_code failure_;
        std::optional<Sent> unconfirmed_;
        steady_clock::time_point ready_at_{steady_clock::time_point::min()};
        std::vector<Feature const*> features_;
        std::vector<uvc::Control> controls_;
    };
}

#endif
