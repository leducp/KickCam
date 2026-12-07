#include <linux/uvcvideo.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

#include "SysfsAttribute.h"
#include "kickcam/realsense/Discovery.h"
#include "kickcam/realsense/Stream.h"
#include "realsense/Xu.h"
#include "realsense/XuControls.h"
#include "uvc/Description.h"
#include "uvc/v4l2/Node.h"

namespace kickcam::realsense
{
    namespace
    {
        namespace fs = std::filesystem;

        constexpr int INTEL = 0x8086;

        // Each product joins once a unit has been checked on the bench.
        constexpr std::array<int, 1> PRODUCTS{0x0b5c}; // D455

        // D455: uvc names the sources after the streaming interfaces "Depth", "Y" and "RGB".
        constexpr std::array<std::pair<std::string_view, std::string_view>, 3> SOURCES
        {{
            {" - Depth", "Depth"},
            {" - Y", "Infrared"},
            {" - RGB", "Color"},
        }};

        // node: the sysfs class directory of a video node.
        bool supported(fs::path const& node)
        {
            fs::path const usb = node / "device" / "..";
            return hex_attribute(usb / "idVendor") == INTEL and std::ranges::contains(PRODUCTS, hex_attribute(usb / "idProduct"));
        }

        result<void> query(int fd, uint8_t unit, uint8_t selector, uint8_t request, std::span<uint8_t> data)
        {
            uvc_xu_control_query control{unit, selector, request, static_cast<uint16_t>(data.size()), data.data()};
            return uvc::v4l2::io(fd, UVCIOC_CTRL_QUERY, &control);
        }

        class Source final : public Device
        {
        public:
            Source(uvc::v4l2::Queried queried, Role role)
                : own_{queried.ids.size()}
                , xu_{std::bind_front(query, queried.fd)}
                , controls_{xu_}
                , node_{queried.fd, model_of(std::move(queried.model), controls_.controls(), role), std::move(queried.ids), &controls_}
            {
            }

            uvc::Device& node()
            {
                return node_;
            }

            result<void> probed() const
            {
                return controls_.probed();
            }

            result<void> read(uint64_t address, std::span<uint8_t> data) override
            {
                return node_.read(address, data);
            }

            result<void> write(uint64_t address, std::span<uint8_t const> data) override
            {
                return node_.write(address, data);
            }

            result<std::string> xml() override
            {
                return uvc::describe(node_.model(), {own_, "RealSenseControl"});
            }

        private:
            std::size_t own_; // the node's V4L2 controls, before the depth unit's
            Xu xu_;
            XuControls controls_;
            uvc::v4l2::Node node_; // declared last: it calls controls_
        };
    }

    result<std::vector<Discovered>> discover()
    {
        auto sources = uvc::discover();
        if (not sources)
        {
            return std::unexpected(sources.error());
        }
        std::vector<Discovered> claimed;
        for (uvc::Discovered& source : *sources)
        {
            if (not supported(fs::path{"/sys/class/video4linux"} / fs::path{source.id}.filename()))
            {
                continue;
            }
            for (auto const& [interface, name] : SOURCES)
            {
                if (source.source.ends_with(interface))
                {
                    source.source = name;
                }
            }
            claimed.push_back({std::move(source.info), std::move(source.id), std::move(source.bus), std::move(source.source)});
        }
        return claimed;
    }

    result<std::unique_ptr<Device>> Device::open(std::string_view id)
    {
        auto queried = uvc::v4l2::query_node(id);
        if (not queried)
        {
            return std::unexpected(queried.error());
        }
        if (not supported(uvc::v4l2::sysfs_of(queried->fd)))
        {
            ::close(queried->fd);
            return make_unexpected(Errc::not_available);
        }
        auto role = role_of(queried->model);
        if (not role)
        {
            ::close(queried->fd);
            return std::unexpected(role.error());
        }
        auto source = std::make_unique<Source>(std::move(*queried), *role);
        auto probed = source->probed();
        if (not probed)
        {
            return std::unexpected(probed.error());
        }
        return source;
    }

    result<std::unique_ptr<uvc::Stream>> Stream::open(Device& device)
    {
        auto* source = dynamic_cast<Source*>(&device);
        assert(source != nullptr);
        return uvc::Stream::open(source->node());
    }
}
