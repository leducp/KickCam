#ifndef KICKCAM_TESTS_UNIT_UVC_FAKE_BACKEND_H
#define KICKCAM_TESTS_UNIT_UVC_FAKE_BACKEND_H

#include <system_error>
#include <vector>

#include "uvc/Backend.h"

namespace kickcam::uvc
{
    // A table of control values and a current mode. Every call fails with failure when it is set.
    class FakeBackend : public Backend
    {
    public:
        result<int64_t> get_control(std::size_t index) override;
        result<void> set_control(std::size_t index, int64_t value) override;
        result<bool> control_locked(std::size_t index) override;
        result<Mode> mode() override;
        result<void> set_mode(Mode const& mode) override;
        result<uint32_t> payload_size() override;
        result<void> start() override;
        result<void> stop() override;
        bool acquiring() const override;

        std::vector<int64_t> values = std::vector<int64_t>(64);
        std::vector<bool> locked = std::vector<bool>(64);
        std::vector<bool> unreadable = std::vector<bool>(64); // get_control fails with EIO
        Mode current{};
        uint32_t payload{0};
        bool streaming{false};
        std::error_code failure;
        std::error_code write_failure; // set_control and set_mode only; set_mode applies the mode before failing
        int set_modes{0};
    };
}

#endif
