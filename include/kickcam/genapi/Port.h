#ifndef KICKCAM_GENAPI_PORT_H
#define KICKCAM_GENAPI_PORT_H

#include <cstdint>
#include <expected>
#include <span>
#include <system_error>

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
    };
}

#endif
