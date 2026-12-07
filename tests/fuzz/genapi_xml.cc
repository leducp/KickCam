#include <cstddef>
#include <cstdint>
#include <string_view>

#include "common/helpers.h"
#include "kickcam/genapi/NodeMap.h"
#include "MemoryPort.h"

using namespace kickcam;

extern "C" int LLVMFuzzerTestOneInput(uint8_t const* data, std::size_t size)
{
    if (size > 64 * 1024)
    {
        return -1;
    }
    std::string_view const xml{reinterpret_cast<char const*>(data), size};
    genapi::MemoryPort port;
    port.memory = pattern(4096);
    auto map = genapi::NodeMap::parse(xml, port);
    if (map)
    {
        exercise(*map, xml, 64);
    }
    return 0;
}
