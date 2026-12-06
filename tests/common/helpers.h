#ifndef KICKCAM_TESTS_COMMON_HELPERS_H
#define KICKCAM_TESTS_COMMON_HELPERS_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <system_error>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/genapi/NodeMap.h"
#include "gev/Socket.h"

namespace kickcam
{
    // Empty when the result holds a value.
    template<typename T>
    std::error_code error_of(result<T> const& done)
    {
        if (done)
        {
            return {};
        }
        return done.error();
    }

    // Bytes that do not repeat every 256, so data placed at the wrong offset shows.
    std::vector<uint8_t> pattern(std::size_t size);

    // A UDP socket on a free port.
    gev::Socket open_socket();

    struct Reads
    {
        int count{0};
        std::vector<std::string> failed; // "name: error"
    };

    // Reads every readable feature under the Root category once.
    Reads read_all(genapi::NodeMap const& map);
}

#endif
