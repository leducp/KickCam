#include <charconv>
#include <fstream>

#include "SysfsAttribute.h"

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
}
