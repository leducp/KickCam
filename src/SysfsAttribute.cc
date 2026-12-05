#include <charconv>
#include <fstream>

#include "SysfsAttribute.h"

namespace kickcam
{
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
        std::string const text = attribute(path);
        int value = -1;
        std::from_chars(text.data(), text.data() + text.size(), value, 16);
        return value;
    }
}
