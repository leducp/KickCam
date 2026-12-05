#include <array>

#include "kickcam/bytes.h"
#include "gev/Register32.h"

namespace kickcam::gev
{
    result<uint32_t> read32(genapi::Port& port, uint64_t address)
    {
        std::array<uint8_t, 4> bytes{};
        auto done = port.read(address, bytes);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        return load<std::endian::big, uint32_t>(bytes.data());
    }

    result<void> write32(genapi::Port& port, uint64_t address, uint32_t value)
    {
        std::array<uint8_t, 4> bytes{};
        store<std::endian::big, uint32_t>(bytes.data(), value);
        return port.write(address, bytes);
    }
}
