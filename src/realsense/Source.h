#ifndef KICKCAM_REALSENSE_SOURCE_H
#define KICKCAM_REALSENSE_SOURCE_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>

#include "kickcam/Error.h"
#include "kickcam/realsense/Calibration.h"
#include "kickcam/realsense/Device.h"
#include "realsense/Monitor.h"
#include "realsense/Window.h"
#include "realsense/Xu.h"
#include "realsense/XuControls.h"
#include "uvc/v4l2/Node.h"

namespace kickcam::realsense
{
    // A RealSense source: a uvc node with the depth unit's controls after its own, and the registers and features of
    // Window from uvc's address::EXTENSION.
    class Source final : public Device
    {
    public:
        // xu reaches the depth unit through the source's node. monitor reaches the hardware monitor through monitor_fd, a
        // descriptor of the device's first capture node, which the source closes; -1 when it could not be opened. Reads
        // the calibration once.
        Source(uvc::v4l2::Queried queried, Query xu, Query monitor, int monitor_fd, Role role);
        ~Source() override;

        Source(Source const&) = delete;
        Source& operator=(Source const&) = delete;

        // Fails with what stopped the depth unit's probe.
        result<void> probed() const;

        uvc::v4l2::Node& node();

        // Called on each AcquisitionStart that starts the stopped source, before it starts; none when empty.
        void on_start(std::function<void()> callback);

        result<void> read(uint64_t address, std::span<uint8_t> data) override;

        // An AcquisitionStart that starts a stopped depth source first reads its depth calibration again: advanced mode
        // can change the depth units. A failure keeps the previous values.
        result<void> write(uint64_t address, std::span<uint8_t const> data) override;

        result<std::string> xml() override;
        result<void> monitor_status() const override;
        result<Calibration> calibration() override;

    private:
        bool acquiring();

        int monitor_fd_;
        Monitor monitor_;
        Role role_;
        std::size_t own_; // the node's V4L2 controls, before the depth unit's
        Xu xu_;
        XuControls controls_;
        uvc::v4l2::Node node_; // after controls_, which it calls
        Window window_;
        std::string firmware_;
        result<void> status_;
        std::function<void()> on_start_;
    };
}

#endif
