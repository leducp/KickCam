#ifndef KICKCAM_REALSENSE_SOURCE_H
#define KICKCAM_REALSENSE_SOURCE_H

#include <cstdint>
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
        // The source owns monitor_fd for the first capture node (-1 if unavailable). Use xu on the source node after
        // finish() succeeds.
        Source(uvc::v4l2::Queried queried, Query xu, Query monitor, int monitor_fd, Role role);
        ~Source() override;

        Source(Source const&) = delete;
        Source& operator=(Source const&) = delete;

        // On Errc::busy, resume from ready_at(). Probe errors fail the open. Other monitor errors reach
        // monitor_status() and leave out DeviceFirmwareVersion and the Scan3d features.
        result<void> finish();

        uvc::v4l2::Node& node();

        // D455 advanced mode can change depth units. Call before a stopped depth source starts: a busy monitor fails
        // with Errc::busy, and the next call resumes the read; another failure keeps the previous values.
        result<void> refresh_calibration();
        // Ends a busy monitor read: releases the monitor lock, and the next read starts over.
        void cancel_monitor();

        result<void> read(uint64_t address, std::span<uint8_t> data) override;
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
    };
}

#endif
