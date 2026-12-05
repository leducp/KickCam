#ifndef KICKCAM_TESTS_COMMON_MEMORY_PORT_H
#define KICKCAM_TESTS_COMMON_MEMORY_PORT_H

#include <cstdint>
#include <initializer_list>
#include <system_error>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/genapi/Port.h"

namespace kickcam::genapi
{
    // Register space in memory. Every access fails with failure when it is set, and with Errc::invalid_address past
    // the end.
    class MemoryPort : public Port
    {
    public:
        result<void> read(uint64_t address, std::span<uint8_t> data) override;
        result<void> write(uint64_t address, std::span<uint8_t const> data) override;

        void store(uint64_t address, std::initializer_list<uint8_t> bytes);
        std::vector<uint8_t> load(uint64_t address, std::size_t size) const;

        std::vector<uint8_t> memory = std::vector<uint8_t>(256);
        std::error_code failure;
        int reads{0};
        int writes{0};
    };
}

#endif
