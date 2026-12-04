#include <cassert>
#include <utility>

#include "common/helpers.h"

namespace kickcam
{
    std::vector<uint8_t> pattern(std::size_t size)
    {
        std::vector<uint8_t> bytes(size);
        for (std::size_t i = 0; i < size; ++i)
        {
            bytes[i] = static_cast<uint8_t>(i * 7 + i / 251);
        }
        return bytes;
    }

    gev::Socket open_socket()
    {
        auto socket = gev::Socket::open(0);
        assert(socket);
        return std::move(*socket);
    }
}
