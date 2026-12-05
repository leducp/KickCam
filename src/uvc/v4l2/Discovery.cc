#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <string>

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
            Discovered discovered;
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
            std::string id = "/dev/" + name;
            int const fd = ::open(id.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0)
            {
                continue;
            }
            auto capability = v4l2::capture_capability(fd);
            ::close(fd);
            if (not capability)
            {
                continue;
            }

            int index = 0;
            std::ifstream{node / "index"} >> index;
            std::error_code ignored;
            Discovered discovered{v4l2::device_info(node, *capability), std::move(id), v4l2::text(capability->bus_info),
                                  v4l2::text(capability->card)};
            nodes.push_back({number, index, node, fs::canonical(node / "device", ignored), std::move(discovered)});
        }
        if (error)
        {
            return std::unexpected(error);
        }

        std::ranges::sort(nodes, {}, &Found::number);
        std::vector<Discovered> sources;
        for (Found& found : nodes)
        {
            // uvcvideo gives each streaming interface of a function one capture node, in order.
            auto const stream = std::ranges::count_if(nodes, [&](Found const& other)
            {
                return other.function == found.function and other.index < found.index;
            });
            Discovered& discovered = found.discovered;
            if (not discovered.info.model.empty())
            {
                discovered.source = discovered.info.model;
            }
            std::string const name = v4l2::source_of(found.node, static_cast<std::size_t>(stream));
            if (not name.empty() and name != discovered.source)
            {
                discovered.source += " - " + name;
            }
            sources.push_back(std::move(found.discovered));
        }
        return sources;
    }
}
