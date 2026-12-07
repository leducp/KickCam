#ifndef KICKCAM_REALSENSE_XU_CONTROLS_H
#define KICKCAM_REALSENSE_XU_CONTROLS_H

#include <cstddef>
#include <cstdint>
#include <vector>

#include "kickcam/Error.h"
#include "realsense/Xu.h"
#include "uvc/Backend.h"
#include "uvc/Model.h"

namespace kickcam::realsense
{
    struct Feature;

    // The depth unit controls a source exposes.
    class XuControls final : public uvc::Controls
    {
    public:
        // Keeps the controls the device answers for with the expected GET_INFO and GET_LEN; leaves out those it does not
        // have, as on a node that does not reach the depth unit. Any other failure stops the probe: see probed().
        XuControls(Xu& xu);

        // Fails with what stopped the probe, Errc::device_lost when the device is gone.
        result<void> probed() const;

        // In index order.
        std::vector<uvc::Control> const& controls() const;

        // Fail with Errc::busy while the device applies a value another process set.
        result<int64_t> get_control(std::size_t index) override;
        // Returns once the device has applied the value; fails with Errc::locked when it kept another one.
        result<void> set_control(std::size_t index, int64_t value) override;

        // Laser power is locked while the emitter is off, exposure time while auto exposure is on.
        result<bool> control_locked(std::size_t index) override;

    private:
        result<int64_t> read(uint8_t selector, uint16_t size, uint8_t request);
        // The index of the control on selector, or controls().size() when the device lacks it.
        std::size_t find(uint8_t selector) const;

        Xu& xu_;
        std::error_code failure_;
        std::vector<Feature const*> features_;
        std::vector<uvc::Control> controls_;
    };
}

#endif
