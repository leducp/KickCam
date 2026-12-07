#ifndef KICKCAM_TESTS_COMMON_HELPERS_H
#define KICKCAM_TESTS_COMMON_HELPERS_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/Readiness.h"
#include "kickcam/Stream.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/processing/Format.h"
#include "gev/Socket.h"

namespace kickcam
{
    // Every Bayer pixel format processing converts.
    constexpr std::array<uint32_t, 28> BAYER{
        pfnc::BayerRG8, pfnc::BayerGR8, pfnc::BayerGB8, pfnc::BayerBG8,
        pfnc::BayerRG10, pfnc::BayerGR10, pfnc::BayerGB10, pfnc::BayerBG10,
        pfnc::BayerRG12, pfnc::BayerGR12, pfnc::BayerGB12, pfnc::BayerBG12,
        pfnc::BayerRG16, pfnc::BayerGR16, pfnc::BayerGB16, pfnc::BayerBG16,
        pfnc::BayerRG12Packed, pfnc::BayerGR12Packed, pfnc::BayerGB12Packed, pfnc::BayerBG12Packed,
        pfnc::BayerRG10p, pfnc::BayerGR10p, pfnc::BayerGB10p, pfnc::BayerBG10p,
        pfnc::BayerRG12p, pfnc::BayerGR12p, pfnc::BayerGB12p, pfnc::BayerBG12p};

    // Every Y'CbCr pixel format processing writes.
    constexpr std::array<uint32_t, 6> YCBCR{
        pfnc::YCbCr422_8, pfnc::YCbCr601_422_8, pfnc::YCbCr709_422_8,
        pfnc::YCbCr420_8_YY_CbCr_Semiplanar, pfnc::YCbCr601_420_8_YY_CbCr_Semiplanar, pfnc::YCbCr709_420_8_YY_CbCr_Semiplanar};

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

    // A baseline JPEG stream, written byte by byte: SOI, APP0 (JFIF), SOF0, SOS, `entropy` bytes of coded data
    // without markers, EOI. 55 bytes of markers with three components.
    std::vector<uint8_t> jpeg_stream(uint16_t width, uint16_t height, uint8_t components, std::size_t entropy);

    // A UDP socket on a free port.
    gev::Socket open_socket();

    // The next frame as a caller's loop takes it: wait_any on the stream, then wait(0ns).
    result<Frame> wait_ready(Stream& stream, nanoseconds timeout);

    // The first descriptor of the object's readiness, -1 when none.
    int polled(Waitable auto const& object)
    {
        Readiness const now = readiness(object);
        if (now.fds.empty())
        {
            return -1;
        }
        return now.fds[0].fd;
    }

    struct Reads
    {
        int count{0};
        std::vector<std::string> failed; // "name: error"
    };

    // Reads every readable feature under the Root category once.
    Reads read_all(genapi::NodeMap const& map);

    // Goes through every interface of the first limit nodes the XML names: reads, then writes back what it read.
    // Ignores failures.
    void exercise(genapi::NodeMap const& map, std::string_view xml, std::size_t limit);

    // A complete frame over the whole payload.
    Frame frame_of(std::vector<uint8_t>& payload, uint32_t pixel_format, uint32_t width, uint32_t height, uint16_t padding_x = 0);

    // A Bayer image whose red, green and blue sites hold the given samples.
    std::vector<uint16_t> mosaic(processing::Format format, uint32_t width, uint32_t height, std::array<uint16_t, 3> rgb);

    // Lines of samples, encoded as the depth lays them out.
    std::vector<uint8_t> encode(std::vector<uint16_t> const& samples, std::size_t width, processing::Depth depth);

    // A new empty file in the temporary directory, open as fd(), removed on destruction.
    class TemporaryFile
    {
    public:
        TemporaryFile();
        ~TemporaryFile();
        TemporaryFile(TemporaryFile const&) = delete;
        TemporaryFile& operator=(TemporaryFile const&) = delete;

        std::string const& path() const;
        int fd() const;

    private:
        std::string path_;
        int fd_;
    };
}

#endif
