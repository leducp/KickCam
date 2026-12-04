#ifndef KICKCAM_BYTES_H
#define KICKCAM_BYTES_H

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>

// Multi-byte values in a byte buffer, in the given byte order whatever the host's.
namespace kickcam
{
    // Values of up to 8 bytes: a register's length in a GenApi XML.
    template<std::endian order>
    constexpr uint64_t load(std::span<uint8_t const> bytes)
    {
        static_assert(order == std::endian::big or order == std::endian::little);
        uint64_t value = 0;
        for (std::size_t i = 0; i < bytes.size(); ++i)
        {
            std::size_t index = i;
            if constexpr (order == std::endian::little)
            {
                index = bytes.size() - 1 - i;
            }
            value = (value << 8) | bytes[index];
        }
        return value;
    }

    template<std::endian order>
    constexpr void store(std::span<uint8_t> bytes, uint64_t value)
    {
        static_assert(order == std::endian::big or order == std::endian::little);
        for (std::size_t i = 0; i < bytes.size(); ++i)
        {
            std::size_t index = bytes.size() - 1 - i;
            if constexpr (order == std::endian::little)
            {
                index = i;
            }
            bytes[index] = static_cast<uint8_t>(value);
            value >>= 8;
        }
    }

    template<std::endian order, std::unsigned_integral T>
    constexpr T load(uint8_t const* bytes)
    {
        return static_cast<T>(load<order>(std::span<uint8_t const>{bytes, sizeof(T)}));
    }

    // The value's type gives the width.
    template<std::endian order, std::unsigned_integral T>
    constexpr void store(uint8_t* bytes, T value)
    {
        store<order>(std::span<uint8_t>{bytes, sizeof(T)}, value);
    }
}

#endif
