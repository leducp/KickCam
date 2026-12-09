#ifndef KICKCAM_UVC_V4L2_NODE_H
#define KICKCAM_UVC_V4L2_NODE_H

#include <linux/videodev2.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kickcam/DeviceInfo.h"
#include "kickcam/Error.h"
#include "kickcam/uvc/Device.h"
#include "uvc/Backend.h"
#include "uvc/Model.h"
#include "uvc/Registers.h"
#include "uvc/v4l2/Mapping.h"

namespace kickcam::uvc::v4l2
{
    // Retries when a signal interrupts the call. Failures are errno values.
    result<void> io(int fd, unsigned long request, void* argument);

    // Fails with Errc::not_available unless the node captures single-planar video.
    result<v4l2_capability> capture_capability(int fd);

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

    // Driver buffers of one type, requested with VIDIOC_REQBUFS before map().
    class MappedBuffers
    {
    public:
        static constexpr uint32_t MAX = 8;

        // Maps and queues the first count buffers, at most MAX. A failure leaves the buffers mapped so far.
        result<void> map(int fd, uint32_t type, uint32_t count);
        void unmap();

        std::span<uint8_t> operator[](uint32_t index) const;
        uint32_t size() const;

    private:
        std::array<std::span<uint8_t>, MAX> buffers_{};
        uint32_t count_{0};
    };

    struct Queried
    {
        int fd;
        Model model;
        std::vector<uint32_t> ids; // V4L2 control id of each Model::controls entry
        Driver driver{Driver::other};
    };

    result<Queried> query_node(std::string_view id);

    class Node final : public Device, private Backend
    {
    public:
        Node(int fd, Model model, std::vector<uint32_t> ids, Driver driver = Driver::other);
        ~Node() override;

        int fd() const;
        Driver driver() const;
        Model const& model() const;
        Registers& registers();

        // Set by the stream. Streaming-only control writes wait again for the first frame after an allocation.
        void hold_buffers(bool held);
        bool holds_buffers() const;

        // Sends the streaming-only control writes held since the buffers were allocated. Call on each delivered frame.
        result<void> frames_flow();

        // EBUSY while this node holds no buffers: another application owns the node.
        std::error_code owner(std::error_code error) const;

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

        int fd_;
        std::vector<uint32_t> ids_; // V4L2 control id of each Model::controls entry
        Driver driver_;
        bool buffers_held_{false};
        bool flowing_{false}; // a frame arrived since the buffers were allocated
        std::vector<std::pair<std::size_t, int64_t>> held_; // control index and value, in first-write order
        Registers registers_; // reads controls through this node while it is built: declared after what they use
    };
}

#endif
