#ifndef KICKCAM_UVC_V4L2_NODE_H
#define KICKCAM_UVC_V4L2_NODE_H

#include <linux/videodev2.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "kickcam/DeviceInfo.h"
#include "kickcam/Error.h"
#include "kickcam/uvc/Device.h"
#include "uvc/Backend.h"
#include "uvc/Model.h"
#include "uvc/Registers.h"

namespace kickcam::uvc::v4l2
{
    // Retries when a signal interrupts the call. Failures are errno values.
    result<void> io(int fd, unsigned long request, void* argument);

    // Fails with Errc::not_available unless the node captures single-planar video.
    result<v4l2_capability> capture_capability(int fd);

    // The node's sysfs class directory.
    std::filesystem::path sysfs_of(int fd);

    // A NUL-padded string field of a V4L2 structure.
    template<std::size_t N>
    std::string text(uint8_t const (&field)[N])
    {
        char const* chars = reinterpret_cast<char const*>(field);
        return std::string{chars, ::strnlen(chars, N)};
    }

    // The USB identity, else the driver and card names.
    DeviceInfo device_info(std::filesystem::path const& node, v4l2_capability const& capability);

    // What AcquisitionStart and AcquisitionStop drive: the node's stream.
    class Acquisition
    {
    public:
        virtual ~Acquisition() = default;

        virtual result<void> start() = 0;
        virtual result<void> stop() = 0;
        virtual bool streaming() const = 0;
    };

    // The controls a backend built on uvc adds after a node's own: index 0 is the first of them in Model::controls.
    class Controls
    {
    public:
        virtual ~Controls() = default;

        virtual result<int64_t> get(std::size_t index) = 0;
        virtual result<void> set(std::size_t index, int64_t value) = 0;
        virtual result<bool> locked(std::size_t index) = 0;
    };

    // A capture node opened and queried: what a Node is built from.
    struct Queried
    {
        int fd;
        Model model;
        std::vector<uint32_t> ids; // V4L2 control id of each Model::controls entry
    };

    // Opens id and queries it. Fails as Device::open does.
    result<Queried> query_node(std::string_view id);

    // A V4L2 capture node: the Device, over itself as the Backend.
    class Node final : public Device, private Backend
    {
    public:
        // extra: serves the controls past ids, and must outlive the node.
        Node(int fd, Model model, std::vector<uint32_t> ids, Controls* extra = nullptr);
        ~Node() override;

        int fd() const;
        Model const& model() const;

        // AcquisitionStart fails with Errc::not_available while no acquisition is attached.
        void attach(Acquisition* acquisition);
        bool attached() const;

        result<void> read(uint64_t address, std::span<uint8_t> data) override;
        result<void> write(uint64_t address, std::span<uint8_t const> data) override;
        result<std::string> xml() override;

    private:
        result<int64_t> get_control(std::size_t index) override;
        result<void> set_control(std::size_t index, int64_t value) override;
        result<bool> control_locked(std::size_t index) override;
        result<Mode> mode() override;
        result<void> set_mode(Mode const& mode) override;
        result<uint32_t> payload_size() override;
        result<void> start() override;
        result<void> stop() override;
        bool acquiring() const override;

        int fd_;
        std::vector<uint32_t> ids_; // V4L2 control id of the first Model::controls entries
        Controls* extra_;
        Registers registers_;
        Acquisition* acquisition_{nullptr};
    };
}

#endif
