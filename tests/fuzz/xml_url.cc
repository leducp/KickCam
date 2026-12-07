#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <tuple>

#include "kickcam/Xml.h"
#include "MemoryPort.h"

using namespace kickcam;

// The URL, a newline, then the register space Local: URLs read.
extern "C" int LLVMFuzzerTestOneInput(uint8_t const* data, std::size_t size)
{
    std::string_view const input{reinterpret_cast<char const*>(data), size};
    std::size_t const newline = std::min(input.find('\n'), input.size());
    std::string_view const url = input.substr(0, newline);

    // File: URLs read the host's files.
    std::string lower{url};
    std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower.find("file") != std::string::npos)
    {
        return -1;
    }

    genapi::MemoryPort port;
    port.memory.assign(input.begin() + static_cast<std::ptrdiff_t>(std::min(newline + 1, input.size())), input.end());
    std::ignore = read_xml(port, url);
    return 0;
}
