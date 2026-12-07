#include <zlib.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>
#include <vector>

#include "kickcam/bytes.h"
#include "realsense/Metadata.h"
#include "realsense/Tables.h"

using namespace kickcam;
using namespace kickcam::realsense;

extern "C" int LLVMFuzzerTestOneInput(uint8_t const* data, std::size_t size)
{
    std::span const input{data, size};
    std::ignore = parse_metadata(input);
    std::ignore = firmware_of(input);
    std::ignore = advanced_mode(input);
    std::ignore = depth_units(input);

    // The CRC the header asks for, so that mutations reach the tables' fields.
    std::vector<uint8_t> table{input.begin(), input.end()};
    if (table.size() >= 16)
    {
        std::size_t const body = load<std::endian::little, uint32_t>(&table[4]);
        if (body <= table.size() - 16)
        {
            store<std::endian::little, uint32_t>(&table[12], static_cast<uint32_t>(::crc32(0, &table[16], static_cast<uInt>(body))));
        }
    }
    std::ignore = parse_depth(table);
    auto color = parse_color(table);
    if (color)
    {
        for (auto [width, height] : {std::pair{1280u, 720u}, {640u, 480u}, {1u, 1000u}, {1000u, 1u}})
        {
            std::ignore = color_intrinsics(*color, width, height);
        }
    }
    return 0;
}
