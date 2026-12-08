#ifndef KICKCAM_REALSENSE_SOURCE_H
#define KICKCAM_REALSENSE_SOURCE_H

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/realsense/Calibration.h"
#include "kickcam/realsense/Device.h"
#include "realsense/Features.h"
#include "realsense/Monitor.h"
#include "realsense/Role.h"
#include "realsense/Xu.h"
#include "realsense/XuControls.h"
#include "uvc/v4l2/Node.h"

namespace kickcam::realsense
{
    class Source final : public Device
    {
    public:
        // The source owns monitor_fd for the first capture node (-1 if unavailable). xu uses the source node. Usable once
        // finish() succeeds.
        Source(uvc::v4l2::Queried queried, Query xu, Query monitor, int monitor_fd, Role role);
        ~Source() override;

        Source(Source const&) = delete;
        Source& operator=(Source const&) = delete;

        // Probes the depth unit, reads calibration, then adds the features. Errc::busy at once while the device is busy:
        // calling again from ready_at() resumes. Other probe errors fail; other monitor errors leave DeviceFirmwareVersion
        // and the Scan3d features out and reach monitor_status().
        result<void> finish();

        uvc::v4l2::Node& node();

        // Called on each AcquisitionStart that starts the stopped source, before it starts; none when empty.
        void on_start(std::function<void()> callback);

        result<void> read(uint64_t address, std::span<uint8_t> data) override;

        // D455 advanced mode can change depth units. Refresh calibration before starting a stopped depth source: a busy
        // monitor fails the start with Errc::busy, and the next start resumes the read; another failure keeps the
        // previous values.
        result<void> write(uint64_t address, std::span<uint8_t const> data) override;

        result<std::string> xml() override;
        steady_clock::time_point ready_at() const override;
        result<void> monitor_status() const override;
        result<Calibration> calibration() override;

    private:
        struct Reply
        {
            Command command;
            std::vector<uint8_t> data;
        };

        // Monitor replies come from replies_ first: a read the device answered busy to resumes where it stopped.
        result<std::vector<uint8_t>> fetch(Command const& command);
        result<Calibration> resumed(result<Calibration> read);

        int monitor_fd_;
        Monitor monitor_;
        std::vector<Reply> replies_;
        Role role_;
        Xu xu_;
        XuControls controls_;
        uvc::v4l2::Node node_;
        std::string firmware_;
        result<void> status_;
        bool probed_{false};
        std::optional<Features> features_;
        std::function<void()> on_start_;
    };
}

#endif
