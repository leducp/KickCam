#include <algorithm>
#include <charconv>
#include <fstream>
#include <system_error>
#include <vector>

#include "uvc/v4l2/Sysfs.h"

namespace kickcam::uvc::v4l2
{
    namespace
    {
        namespace fs = std::filesystem;

        // The first line, without trailing blanks: some devices pad their strings.
        std::string attribute(fs::path const& path)
        {
            std::ifstream file{path};
            std::string line;
            std::getline(file, line);
            while (not line.empty() and (line.back() == ' ' or line.back() == '\t'))
            {
                line.pop_back();
            }
            return line;
        }

        int hex_attribute(fs::path const& path)
        {
            std::string const text = attribute(path);
            int value = -1;
            std::from_chars(text.data(), text.data() + text.size(), value, 16);
            return value;
        }

        struct Interface
        {
            int number;
            int subclass;
            fs::path path;
        };

        constexpr int VIDEO_CLASS = 0x0E;
        constexpr int VIDEO_CONTROL = 0x01;
        constexpr int VIDEO_STREAMING = 0x02;
    }

    DeviceInfo usb_info(fs::path const& node)
    {
        fs::path const usb = node / "device" / "..";
        return DeviceInfo{attribute(usb / "manufacturer"), attribute(usb / "product"), attribute(usb / "serial"),
                          attribute(usb / "bcdDevice"), ""};
    }

    std::string source_of(fs::path const& node, std::size_t stream)
    {
        std::error_code error;
        fs::path const control = fs::canonical(node / "device", error);
        if (error)
        {
            return {};
        }
        int const control_number = hex_attribute(control / "bInterfaceNumber");

        std::vector<Interface> interfaces;
        for (fs::directory_iterator it{control.parent_path(), error}; not error and it != fs::directory_iterator{}; it.increment(error))
        {
            if (hex_attribute(it->path() / "bInterfaceClass") == VIDEO_CLASS)
            {
                interfaces.push_back({hex_attribute(it->path() / "bInterfaceNumber"), hex_attribute(it->path() / "bInterfaceSubClass"),
                                      it->path()});
            }
        }
        std::ranges::sort(interfaces, {}, &Interface::number);

        // The streaming interfaces of a function follow its control interface, in the order uvcvideo creates nodes.
        std::string name;
        std::size_t found = 0;
        for (Interface const& interface : interfaces)
        {
            if (interface.number <= control_number)
            {
                continue;
            }
            if (interface.subclass == VIDEO_CONTROL)
            {
                break;
            }
            if (interface.subclass != VIDEO_STREAMING)
            {
                continue;
            }
            if (found == stream)
            {
                name = attribute(interface.path / "interface");
                break;
            }
            ++found;
        }
        if (name.empty())
        {
            name = attribute(control / "interface");
        }

        std::string const product = attribute(control / ".." / "product");
        if (not product.empty() and name.size() > product.size() and name.starts_with(product))
        {
            std::size_t start = product.size();
            while (start < name.size() and name[start] == ' ')
            {
                ++start;
            }
            name.erase(0, start);
        }
        return name;
    }
}
