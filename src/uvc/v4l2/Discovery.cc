#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>

#include "SysfsAttribute.h"
#include "kickcam/Error.h"
#include "kickcam/uvc/Discovery.h"
#include "uvc/v4l2/Node.h"
#include "uvc/v4l2/Sysfs.h"

namespace kickcam::uvc
{
    namespace
    {
        namespace fs = std::filesystem;

        struct Found
        {
            int number;        // N of /dev/videoN
            int index;         // the node's rank among the nodes of its function
            fs::path node;     // sysfs class directory
            fs::path function; // the interface the node belongs to
            bool opened;
            std::optional<Discovered> capture; // none for another kind of node, or one that cannot be opened
            std::size_t stream{0};             // the capture node's streaming interface, among those of its function
        };
    }

    result<std::vector<Discovered>> discover()
    {
        std::vector<Found> nodes;
        std::error_code error;
        fs::directory_iterator it{"/sys/class/video4linux", error};
        if (error == std::errc::no_such_file_or_directory)
        {
            return std::vector<Discovered>{};
        }
        for (; not error and it != fs::directory_iterator{}; it.increment(error))
        {
            fs::path const node = it->path();
            std::string const name = node.filename().string();
            int number = -1;
            if (not name.starts_with("video") or std::from_chars(name.data() + 5, name.data() + name.size(), number).ec != std::errc{})
            {
                continue;
            }
            std::error_code ignored;
            Found found{number, decimal_attribute(node / "index"), node, fs::canonical(node / "device", ignored), false, {}};
            std::string id = "/dev/" + name;
            int const fd = ::open(id.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
            if (fd >= 0)
            {
                found.opened = true;
                auto capability = v4l2::capture_capability(fd);
                ::close(fd);
                if (capability)
                {
                    found.capture = Discovered{v4l2::device_info(node, *capability), std::move(id), v4l2::text(capability->bus_info),
                                               v4l2::text(capability->card)};
                }
            }
            nodes.push_back(std::move(found));
        }
        if (error)
        {
            return std::unexpected(error);
        }

        // uvcvideo gives each streaming interface of a function a capture node, then a metadata node. A node that cannot
        // be opened is taken as the metadata node when it follows a capture node, else as a capture node.
        std::ranges::sort(nodes, {}, &Found::index);
        std::map<fs::path, std::pair<std::size_t, bool>> functions; // streams so far, and whether the last node captures
        for (Found& found : nodes)
        {
            auto& [streams, after_capture] = functions[found.function];
            bool const capture = found.capture.has_value() or (not found.opened and not after_capture);
            found.stream = streams;
            if (capture)
            {
                ++streams;
            }
            after_capture = capture;
        }

        std::ranges::sort(nodes, {}, &Found::number);
        std::vector<Discovered> sources;
        for (Found& found : nodes)
        {
            if (not found.capture)
            {
                continue;
            }
            Discovered& discovered = *found.capture;
            if (not discovered.info.model.empty())
            {
                discovered.source = discovered.info.model;
            }
            std::string const name = v4l2::source_of(found.node, found.stream);
            if (not name.empty() and name != discovered.source)
            {
                discovered.source += " - " + name;
            }
            sources.push_back(std::move(discovered));
        }
        return sources;
    }
}
