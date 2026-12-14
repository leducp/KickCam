#include <fcntl.h>
#include <linux/uvcvideo.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cerrno>
#include <cmath>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

#include "Listing.h"
#include "SysfsAttribute.h"
#include "kickcam/realsense/Device.h"
#include "kickcam/realsense/Stream.h"
#include "realsense/Metadata.h"
#include "realsense/Source.h"
#include "uvc/v4l2/Node.h"

namespace kickcam::realsense
{
    namespace
    {
        namespace fs = std::filesystem;

        constexpr int INTEL = 0x8086;

        constexpr std::array<int, 1> PRODUCTS{0x0b5c}; // D455

        // The D455 labels its UVC streaming interfaces "Depth", "Y" and "RGB".
        constexpr std::array<std::pair<std::string_view, std::string_view>, 3> SOURCES
        {{
            {" - Depth", "Depth"},
            {" - Y", "Infrared"},
            {" - RGB", "Color"},
        }};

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

        class Finishing final : public Opening<Device>
        {
        public:
            Finishing(std::unique_ptr<Source> source)
                : source_{std::move(source)}
            {
            }

            result<std::unique_ptr<Device>> step() override
            {
                assert(source_);
                auto done = source_->finish();
                if (not done)
                {
                    if (done.error() == Errc::busy)
                    {
                        retry_at_ = retry_at(*source_, steady_clock::now());
                        return make_unexpected(Errc::again);
                    }
                    return std::unexpected(done.error());
                }
                return std::move(source_);
            }

            steady_clock::time_point ready_at() const override
            {
                return std::max(source_->ready_at(), retry_at_);
            }

        private:
            std::unique_ptr<Source> source_;
            steady_clock::time_point retry_at_{steady_clock::time_point::min()};
        };

        // librealsense locks the first capture node of the D455 depth function.
        fs::path depth_node(fs::path const& node)
        {
            std::error_code error;
            fs::path const usb = fs::canonical(node / "device" / "..", error);
            int first = -1;
            fs::path found;
            for (fs::directory_iterator it{usb, error}; not error and it != fs::directory_iterator{}; it.increment(error))
            {
                int const number = hex_attribute(it->path() / "bInterfaceNumber");
                std::error_code missing;
                for (fs::directory_iterator video{it->path() / "video4linux", missing}; not missing and video != fs::directory_iterator{};
                     video.increment(missing))
                {
                    if ((first < 0 or number < first) and attribute(video->path() / "index") == "0")
                    {
                        first = number;
                        found = fs::path{"/sys/class/video4linux"} / video->path().filename();
                    }
                }
            }
            return found;
        }
    }

    void claim(std::vector<Discovered>& sources)
    {
        for (Discovered& source : sources)
        {
            fs::path const node = std::string_view{source.spec}.substr(source.spec.find(':') + 1);
            if (not supported(fs::path{"/sys/class/video4linux"} / node.filename()))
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
            // The D4xx reports its product name as its USB manufacturer too: "Intel(R) RealSense(TM) Depth Camera 455".
            constexpr std::string_view BRANDED{"Intel(R) "};
            source.info.vendor = "Intel";
            if (source.info.model.starts_with(BRANDED))
            {
                source.info.model.erase(0, BRANDED.size());
            }
            source.spec = "realsense:" + node.string();
        }
    }

    result<std::unique_ptr<Opening<Device>>> Device::open(std::string_view id)
    {
        auto queried = uvc::v4l2::query_node(id);
        if (not queried)
        {
            return std::unexpected(queried.error());
        }
        fs::path const node = uvc::v4l2::sysfs_of(queried->fd);
        if (not supported(node))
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
        fs::path const depth = depth_node(node);
        int const monitor = ::open(("/dev" / depth.filename()).c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        int const fd = queried->fd;
        return std::make_unique<Finishing>(
            std::make_unique<Source>(std::move(*queried), std::bind_front(query, fd), std::bind_front(query, monitor), monitor, *role));
    }

    result<std::unique_ptr<Stream>> Stream::open(Device& device)
    {
        auto* source = dynamic_cast<Source*>(&device);
        assert(source != nullptr);
        return stream_of(*source);
    }
}
