#include <algorithm>

#include "kickcam/Error.h"
#include "MemoryPort.h"

namespace kickcam::genapi
{
    result<void> MemoryPort::read(uint64_t address, std::span<uint8_t> data)
    {
        ++reads;
        if (failure)
        {
            return std::unexpected(failure);
        }
        if (address > memory.size() or data.size() > memory.size() - address)
        {
            return make_unexpected(Errc::invalid_address);
        }
        std::ranges::copy_n(memory.begin() + static_cast<std::ptrdiff_t>(address), static_cast<std::ptrdiff_t>(data.size()), data.begin());
        return {};
    }

    result<void> MemoryPort::write(uint64_t address, std::span<uint8_t const> data)
    {
        ++writes;
        if (failure)
        {
            return std::unexpected(failure);
        }
        if (address > memory.size() or data.size() > memory.size() - address)
        {
            return make_unexpected(Errc::invalid_address);
        }
        std::ranges::copy(data, memory.begin() + static_cast<std::ptrdiff_t>(address));
        return {};
    }

    void MemoryPort::store(uint64_t address, std::initializer_list<uint8_t> bytes)
    {
        std::ranges::copy(bytes, memory.begin() + static_cast<std::ptrdiff_t>(address));
    }

    std::vector<uint8_t> MemoryPort::load(uint64_t address, std::size_t size) const
    {
        auto first = memory.begin() + static_cast<std::ptrdiff_t>(address);
        return {first, first + static_cast<std::ptrdiff_t>(size)};
    }
}
