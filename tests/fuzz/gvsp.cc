#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>

#include "gev/Gvsp.h"

using namespace kickcam::gev;

extern "C" int LLVMFuzzerTestOneInput(uint8_t const* data, std::size_t size)
{
    auto packet = gvsp::decode(std::span{data, size});
    if (packet)
    {
        std::ignore = gvsp::decode_leader(packet->data);
    }
    return 0;
}
