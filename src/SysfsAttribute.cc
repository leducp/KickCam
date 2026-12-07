#include <sys/stat.h>
#include <sys/sysmacros.h>

#include <cerrno>
#include <charconv>
#include <format>
#include <fstream>

#include "SysfsAttribute.h"
#include "System.h"

namespace kickcam
{
    namespace
    {
        int number_attribute(std::filesystem::path const& path, int base)
        {
            std::string const text = attribute(path);
            int value = -1;
            auto const [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, base);
            if (error != std::errc{} or end != text.data() + text.size())
            {
                return -1;
            }
            return value;
        }
    }

    std::string attribute(std::filesystem::path const& path)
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

    int hex_attribute(std::filesystem::path const& path)
    {
        return number_attribute(path, 16);
    }

    int decimal_attribute(std::filesystem::path const& path)
    {
        return number_attribute(path, 10);
    }

    result<std::filesystem::path> char_device(std::string const& node)
    {
        struct stat status{};
        if (::stat(node.c_str(), &status) < 0)
        {
            if (errno == ENOENT)
            {
                return make_unexpected(Errc::device_lost);
            }
            return last_error();
        }
        if (not S_ISCHR(status.st_mode))
        {
            return make_unexpected(Errc::not_available);
        }
        return std::format("/sys/dev/char/{}:{}", major(status.st_rdev), minor(status.st_rdev));
    }
}
