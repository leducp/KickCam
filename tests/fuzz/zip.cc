#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>

#include "Zip.h"

extern "C" int LLVMFuzzerTestOneInput(uint8_t const* data, std::size_t size)
{
    std::ignore = kickcam::unzip(std::span{data, size});
    return 0;
}
