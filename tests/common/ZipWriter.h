#ifndef KICKCAM_TESTS_COMMON_ZIP_WRITER_H
#define KICKCAM_TESTS_COMMON_ZIP_WRITER_H

#include <cstdint>
#include <string_view>
#include <vector>

namespace kickcam
{
    struct ZipOptions
    {
        uint16_t method{8};      // 0 stored, 8 deflated; anything else is written as stored bytes
        bool descriptor{false};  // sizes and CRC in a data descriptor, zero in the local header
        std::string_view comment{};
    };

    // A zip archive holding one file.
    std::vector<uint8_t> zip(std::string_view name, std::string_view content, ZipOptions options = {});
}

#endif
