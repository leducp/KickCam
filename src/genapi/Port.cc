#include "kickcam/genapi/Port.h"

namespace kickcam::genapi
{
    result<void> Port::prefetch(uint64_t, std::size_t)
    {
        return {};
    }
}
