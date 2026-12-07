#ifndef KICKCAM_TESTS_UNIT_REALSENSE_FAKE_MONITOR_H
#define KICKCAM_TESTS_UNIT_REALSENSE_FAKE_MONITOR_H

#include <zlib.h>

#include <bit>
#include <cstdint>
#include <system_error>
#include <vector>

#include "kickcam/bytes.h"
#include "realsense/Monitor.h"

namespace kickcam::realsense
{
    void put(std::vector<uint8_t>& table, std::size_t offset, float value);

    // A table of size bytes: the header with a computed CRC, then the body fill wrote.
    template<typename Fill>
    std::vector<uint8_t> table(uint16_t type, std::size_t size, Fill fill)
    {
        std::vector<uint8_t> bytes(size);
        fill(bytes);
        bytes[0] = 0x03;
        bytes[1] = 0x01;
        store<std::endian::little>(&bytes[2], type);
        store<std::endian::little>(&bytes[4], static_cast<uint32_t>(size - 16));
        store<std::endian::little>(&bytes[12], static_cast<uint32_t>(::crc32(0, bytes.data() + 16, static_cast<uInt>(size - 16))));
        return bytes;
    }

    // Synthetic coefficients table: 1920x1080, 848x480, a reserved slot, and the D455's odd 576x576 slot.
    std::vector<uint8_t> depth_table(float baseline = -95.0f);

    // Synthetic colour table: 1280x800, a small rotation about z, a translation of (-59, 0.5, 0.25) mm.
    std::vector<uint8_t> color_table();

    // The hardware monitor selector of a D455 with synthetic tables, outside advanced mode.
    struct FakeMonitor
    {
        Query query();
        result<void> transfer(uint8_t unit, uint8_t selector, uint8_t request, std::span<uint8_t> data);

        std::vector<uint8_t> coefficients = depth_table();
        std::vector<uint8_t> color = color_table();
        std::vector<uint32_t> opcodes; // of the commands sent, in order
        std::error_code failure;       // every request fails with it when set

    private:
        Command last_{};
    };
}

#endif
