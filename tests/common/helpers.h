#ifndef KICKCAM_TESTS_COMMON_HELPERS_H
#define KICKCAM_TESTS_COMMON_HELPERS_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <system_error>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/processing/Format.h"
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

    // A complete frame over the whole payload.
    Frame frame_of(std::vector<uint8_t>& payload, uint32_t pixel_format, uint32_t width, uint32_t height, uint16_t padding_x = 0);

    // A Bayer image whose red, green and blue sites hold the given samples.
    std::vector<uint16_t> mosaic(processing::Format format, uint32_t width, uint32_t height, std::array<uint16_t, 3> rgb);

    // Lines of samples, encoded as the depth lays them out.
    std::vector<uint8_t> encode(std::vector<uint16_t> const& samples, std::size_t width, processing::Depth depth);
}

#endif
