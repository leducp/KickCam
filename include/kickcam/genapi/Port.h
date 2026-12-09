#ifndef KICKCAM_GENAPI_PORT_H
#define KICKCAM_GENAPI_PORT_H

#include <cstddef>
#include <cstdint>
#include <span>

#include "kickcam/Error.h"

namespace kickcam::genapi
{
    // Register space of a device, as the GenICam XML addresses it.
    class Port
    {
    public:
        virtual ~Port() = default;

        virtual result<void> read(uint64_t address, std::span<uint8_t> data) = 0;
        virtual result<void> write(uint64_t address, std::span<uint8_t const> data) = 0;

        // Errc::again while a port that reads in steps still lacks bytes of the range; reads nothing into the caller.
        virtual result<void> prefetch(uint64_t address, std::size_t size);
    };
}

#endif
