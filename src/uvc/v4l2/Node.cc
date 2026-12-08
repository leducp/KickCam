#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstring>
#include <format>
#include <string>

#include "System.h"
#include "kickcam/Error.h"
#include "uvc/v4l2/Mapping.h"
#include "uvc/v4l2/Node.h"
#include "uvc/v4l2/Sysfs.h"

namespace kickcam::uvc::v4l2
{
    namespace
    {
        bool ended(std::error_code error)
        {
            return error == std::errc::invalid_argument or error == std::errc::inappropriate_io_control_operation;
        }

        result<std::vector<Control>> query_controls(int fd, Driver driver, std::vector<uint32_t>& ids)
        {
            std::vector<Control> controls;
            v4l2_query_ext_ctrl query{};
            query.id = V4L2_CTRL_FLAG_NEXT_CTRL;
            while (true)
            {
                auto queried = io(fd, VIDIOC_QUERY_EXT_CTRL, &query);
                if (not queried)
                {
                    if (ended(queried.error().code))
                    {
                        return controls;
                    }
                    return std::unexpected(queried.error());
                }
                uint32_t const id = query.id;
                query.id |= V4L2_CTRL_FLAG_NEXT_CTRL;
                if (query.flags & V4L2_CTRL_FLAG_DISABLED)
                {
                    continue;
                }

                ControlType type;
                switch (query.type)
                {
                    case V4L2_CTRL_TYPE_INTEGER:      { type = ControlType::integer; break; }
                    case V4L2_CTRL_TYPE_INTEGER64:    { type = ControlType::integer64; break; }
                    case V4L2_CTRL_TYPE_BOOLEAN:      { type = ControlType::boolean; break; }
                    case V4L2_CTRL_TYPE_MENU:         { type = ControlType::menu; break; }
                    case V4L2_CTRL_TYPE_INTEGER_MENU: { type = ControlType::integer_menu; break; }
                    case V4L2_CTRL_TYPE_BUTTON:       { type = ControlType::button; break; }
                    case V4L2_CTRL_TYPE_BITMASK:      { type = ControlType::bitmask; break; }
                    default:                          { continue; }
                }

                Control control{std::string{query.name, ::strnlen(query.name, sizeof(query.name))}, meaning_of(id, type, driver),
                                type, query.minimum, query.maximum, static_cast<int64_t>(query.step), {},
                                (query.flags & V4L2_CTRL_FLAG_READ_ONLY) != 0, (query.flags & V4L2_CTRL_FLAG_WRITE_ONLY) != 0};
                if (type == ControlType::menu or type == ControlType::integer_menu)
                {
                    for (int64_t index = query.minimum; index <= query.maximum; ++index)
                    {
                        v4l2_querymenu menu{};
                        menu.id = id;
                        menu.index = static_cast<uint32_t>(index);
                        auto listed = io(fd, VIDIOC_QUERYMENU, &menu);
                        if (not listed)
                        {
                            if (listed.error() == std::errc::invalid_argument)
                            {
                                continue;
                            }
                            return std::unexpected(listed.error());
                        }
                        MenuEntry entry{index, "", 0};
                        if (type == ControlType::menu)
                        {
                            entry.name = text(menu.name);
                        }
                        else
                        {
                            entry.value = menu.value;
                        }
                        control.entries.push_back(std::move(entry));
                    }
                }
                controls.push_back(std::move(control));
                ids.push_back(id);
            }
        }

        // A stepwise or continuous range gives its two ends.
        result<std::vector<Interval>> query_intervals(int fd, uint32_t fourcc, uint32_t width, uint32_t height)
        {
            std::vector<Interval> intervals;
            v4l2_frmivalenum interval{};
            interval.pixel_format = fourcc;
            interval.width = width;
            interval.height = height;
            for (; ; ++interval.index)
            {
                auto listed = io(fd, VIDIOC_ENUM_FRAMEINTERVALS, &interval);
                if (not listed)
                {
                    if (ended(listed.error().code))
                    {
                        return intervals;
                    }
                    return std::unexpected(listed.error());
                }
                if (interval.type == V4L2_FRMIVAL_TYPE_DISCRETE)
                {
                    intervals.push_back({interval.discrete.numerator, interval.discrete.denominator});
                    continue;
                }
                intervals.push_back({interval.stepwise.min.numerator, interval.stepwise.min.denominator});
                intervals.push_back({interval.stepwise.max.numerator, interval.stepwise.max.denominator});
                return intervals;
            }
        }

        result<std::vector<Format>> query_formats(int fd, Driver driver)
        {
            std::vector<Format> formats;
            v4l2_fmtdesc description{};
            description.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            for (; ; ++description.index)
            {
                auto listed = io(fd, VIDIOC_ENUM_FMT, &description);
                if (not listed)
                {
                    if (ended(listed.error().code))
                    {
                        return formats;
                    }
                    return std::unexpected(listed.error());
                }
                Format format{pixel_format_of(description.pixelformat, driver), description.pixelformat, {}};

                v4l2_frmsizeenum size{};
                size.pixel_format = description.pixelformat;
                for (; ; ++size.index)
                {
                    auto sized = io(fd, VIDIOC_ENUM_FRAMESIZES, &size);
                    if (not sized)
                    {
                        if (ended(sized.error().code))
                        {
                            break;
                        }
                        return std::unexpected(sized.error());
                    }
                    if (size.type == V4L2_FRMSIZE_TYPE_DISCRETE)
                    {
                        format.sizes.push_back({size.discrete.width, size.discrete.height, {}});
                        continue;
                    }
                    format.sizes.push_back({size.stepwise.min_width, size.stepwise.min_height, {}});
                    format.sizes.push_back({size.stepwise.max_width, size.stepwise.max_height, {}});
                    break;
                }
                for (FrameSize& frame_size : format.sizes)
                {
                    auto intervals = query_intervals(fd, description.pixelformat, frame_size.width, frame_size.height);
                    if (not intervals)
                    {
                        return std::unexpected(intervals.error());
                    }
                    frame_size.intervals = std::move(*intervals);
                }
                formats.push_back(std::move(format));
            }
        }

        result<v4l2_format> get_format(int fd)
        {
            v4l2_format format{};
            format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            auto done = io(fd, VIDIOC_G_FMT, &format);
            if (not done)
            {
                return std::unexpected(done.error());
            }
            return format;
        }
    }

    result<void> io(int fd, unsigned long request, void* argument)
    {
        int status;
        do
        {
            status = ::ioctl(fd, request, argument);
        } while (status < 0 and errno == EINTR);
        if (status < 0)
        {
            return last_error();
        }
        return {};
    }

    result<v4l2_capability> capture_capability(int fd)
    {
        v4l2_capability capability{};
        auto queried = io(fd, VIDIOC_QUERYCAP, &capability);
        if (not queried)
        {
            if (queried.error() == std::errc::inappropriate_io_control_operation)
            {
                return make_unexpected(Errc::not_available);
            }
            return std::unexpected(queried.error());
        }
        // capabilities is the union over the device's nodes.
        uint32_t caps = capability.capabilities;
        if (caps & V4L2_CAP_DEVICE_CAPS)
        {
            caps = capability.device_caps;
        }
        if ((caps & V4L2_CAP_VIDEO_CAPTURE) == 0 or (caps & V4L2_CAP_STREAMING) == 0)
        {
            return make_unexpected(Errc::not_available);
        }
        return capability;
    }

    std::filesystem::path sysfs_of(int fd)
    {
        struct stat status{};
        if (::fstat(fd, &status) != 0)
        {
            return {};
        }
        return std::format("/sys/dev/char/{}:{}", major(status.st_rdev), minor(status.st_rdev));
    }

    DeviceInfo device_info(std::filesystem::path const& node, v4l2_capability const& capability)
    {
        DeviceInfo info = usb_info(node);
        if (info.vendor.empty())
        {
            info.vendor = text(capability.driver);
        }
        if (info.model.empty())
        {
            info.model = text(capability.card);
        }
        return info;
    }

    Node::Node(int fd, Model model, std::vector<uint32_t> ids, Driver driver)
        : fd_{fd}
        , ids_{std::move(ids)}
        , driver_{driver}
        , registers_{std::move(model), *this}
    {
        assert(ids_.size() == registers_.model().controls.size());
    }

    Node::~Node()
    {
        ::close(fd_);
    }

    result<void> Node::read(uint64_t address, std::span<uint8_t> data)
    {
        return registers_.read(address, data);
    }

    result<void> Node::write(uint64_t address, std::span<uint8_t const> data)
    {
        return registers_.write(address, data);
    }

    result<std::string> Node::xml()
    {
        return registers_.xml();
    }

    result<int64_t> Node::get_control(std::size_t index)
    {
        auto held = std::ranges::find(held_, index, &std::pair<std::size_t, int64_t>::first);
        if (held != held_.end())
        {
            return held->second;
        }
        v4l2_ext_control control{};
        control.id = ids_[index];
        v4l2_ext_controls controls{};
        controls.which = V4L2_CTRL_WHICH_CUR_VAL;
        controls.count = 1;
        controls.controls = &control;
        auto done = io(fd_, VIDIOC_G_EXT_CTRLS, &controls);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        if (registers_.model().controls[index].type == ControlType::integer64)
        {
            return int64_t{control.value64};
        }
        return int64_t{control.value};
    }

    result<void> Node::set_control(std::size_t index, int64_t value)
    {
        if (streaming_only(ids_[index], driver_) and not (registers_.acquiring() and flowing_))
        {
            auto held = std::ranges::find(held_, index, &std::pair<std::size_t, int64_t>::first);
            if (held != held_.end())
            {
                held->second = value;
            }
            else
            {
                held_.emplace_back(index, value);
            }
            return {};
        }
        v4l2_ext_control control{};
        control.id = ids_[index];
        if (registers_.model().controls[index].type == ControlType::integer64)
        {
            control.value64 = value;
        }
        else
        {
            control.value = static_cast<int32_t>(value);
        }
        v4l2_ext_controls controls{};
        controls.which = V4L2_CTRL_WHICH_CUR_VAL;
        controls.count = 1;
        controls.controls = &control;
        return io(fd_, VIDIOC_S_EXT_CTRLS, &controls);
    }

    result<bool> Node::control_locked(std::size_t index)
    {
        v4l2_query_ext_ctrl query{};
        query.id = ids_[index];
        auto done = io(fd_, VIDIOC_QUERY_EXT_CTRL, &query);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        return (query.flags & (V4L2_CTRL_FLAG_INACTIVE | V4L2_CTRL_FLAG_GRABBED)) != 0;
    }

    result<Mode> Node::mode()
    {
        auto format = get_format(fd_);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        Mode mode{format->fmt.pix.pixelformat, format->fmt.pix.width, format->fmt.pix.height, {0, 0}};

        v4l2_streamparm parameters{};
        parameters.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        auto done = io(fd_, VIDIOC_G_PARM, &parameters);
        if (not done and done.error() != std::errc::inappropriate_io_control_operation)
        {
            return std::unexpected(done.error());
        }
        if (done and (parameters.parm.capture.capability & V4L2_CAP_TIMEPERFRAME))
        {
            mode.interval = {parameters.parm.capture.timeperframe.numerator, parameters.parm.capture.timeperframe.denominator};
        }
        return mode;
    }

    result<void> Node::set_mode(Mode const& mode)
    {
        v4l2_format format{};
        format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        format.fmt.pix.pixelformat = mode.native;
        format.fmt.pix.width = mode.width;
        format.fmt.pix.height = mode.height;
        format.fmt.pix.field = V4L2_FIELD_ANY;
        auto done = io(fd_, VIDIOC_S_FMT, &format);
        if (done and mode.interval.numerator != 0)
        {
            v4l2_streamparm parameters{};
            parameters.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            parameters.parm.capture.timeperframe = {mode.interval.numerator, mode.interval.denominator};
            done = io(fd_, VIDIOC_S_PARM, &parameters);
        }
        if (not done)
        {
            return std::unexpected(Error{owner(done.error().code)});
        }
        return {};
    }

    std::error_code Node::owner(std::error_code error) const
    {
        if (error == std::errc::device_or_resource_busy and not buffers_held_)
        {
            return Errc::access_denied;
        }
        return error;
    }

    result<uint32_t> Node::payload_size()
    {
        return get_format(fd_).transform([](v4l2_format const& format) { return format.fmt.pix.sizeimage; });
    }

    int Node::fd() const
    {
        return fd_;
    }

    Driver Node::driver() const
    {
        return driver_;
    }

    Model const& Node::model() const
    {
        return registers_.model();
    }

    Registers& Node::registers()
    {
        return registers_;
    }

    void Node::hold_buffers(bool held)
    {
        if (held)
        {
            flowing_ = false;
        }
        buffers_held_ = held;
    }

    bool Node::holds_buffers() const
    {
        return buffers_held_;
    }

    result<void> Node::frames_flow()
    {
        if (flowing_)
        {
            return {};
        }
        flowing_ = true;
        result<void> applied;
        for (auto const& [index, value] : held_)
        {
            auto done = set_control(index, value);
            if (not done and applied)
            {
                applied = done;
            }
        }
        held_.clear();
        return applied;
    }

    result<void> MappedBuffers::map(int fd, uint32_t type, uint32_t count)
    {
        for (uint32_t index = 0; index < std::min(count, MAX); ++index)
        {
            v4l2_buffer buffer{};
            buffer.index = index;
            buffer.type = type;
            buffer.memory = V4L2_MEMORY_MMAP;
            auto done = io(fd, VIDIOC_QUERYBUF, &buffer);
            if (not done)
            {
                return done;
            }
            void* data = ::mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, buffer.m.offset);
            if (data == MAP_FAILED)
            {
                return last_error();
            }
            buffers_[count_] = {static_cast<uint8_t*>(data), buffer.length};
            ++count_;
            done = io(fd, VIDIOC_QBUF, &buffer);
            if (not done)
            {
                return done;
            }
        }
        return {};
    }

    void MappedBuffers::unmap()
    {
        for (uint32_t index = 0; index < count_; ++index)
        {
            ::munmap(buffers_[index].data(), buffers_[index].size());
        }
        count_ = 0;
    }

    std::span<uint8_t> MappedBuffers::operator[](uint32_t index) const
    {
        return buffers_[index];
    }

    uint32_t MappedBuffers::size() const
    {
        return count_;
    }

    result<Queried> query_node(std::string_view id)
    {
        auto opened = open_node(std::string{id}, O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (not opened)
        {
            return std::unexpected(opened.error());
        }
        int const fd = *opened;

        Model model;
        std::vector<uint32_t> ids;
        Driver driver = Driver::other;
        auto capability = capture_capability(fd);
        auto controls = capability.and_then([&](v4l2_capability const& found)
        {
            driver = driver_of(text(found.driver));
            return query_controls(fd, driver, ids);
        });
        auto formats = controls.and_then([&](std::vector<Control> const&) { return query_formats(fd, driver); });
        if (not formats)
        {
            ::close(fd);
            if (formats.error() == std::errc::no_such_device)
            {
                return make_unexpected(Errc::device_lost);
            }
            return std::unexpected(formats.error());
        }

        model.info = device_info(sysfs_of(fd), *capability);
        model.controls = std::move(*controls);
        model.formats = std::move(*formats);
        if (not fits(model))
        {
            ::close(fd);
            return make_unexpected(Errc::not_implemented);
        }
        return Queried{fd, std::move(model), std::move(ids), driver};
    }
}

namespace kickcam::uvc
{
    result<std::unique_ptr<Device>> Device::open(std::string_view id)
    {
        return v4l2::query_node(id).transform([](v4l2::Queried&& queried) -> std::unique_ptr<Device>
        {
            return std::make_unique<v4l2::Node>(queried.fd, std::move(queried.model), std::move(queried.ids), queried.driver);
        });
    }
}
