#ifndef KICKCAM_TESTS_COMMON_HELPERS_H
#define KICKCAM_TESTS_COMMON_HELPERS_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "kickcam/Discovery.h"
#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/Readiness.h"
#include "kickcam/Stream.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/gev/Device.h"
#include "kickcam/processing/Format.h"
#include "kickcam/processing/Settings.h"
#include "gev/Socket.h"

namespace kickcam
{
    constexpr std::array<uint32_t, 28> BAYER{
        pfnc::BayerRG8, pfnc::BayerGR8, pfnc::BayerGB8, pfnc::BayerBG8,
        pfnc::BayerRG10, pfnc::BayerGR10, pfnc::BayerGB10, pfnc::BayerBG10,
        pfnc::BayerRG12, pfnc::BayerGR12, pfnc::BayerGB12, pfnc::BayerBG12,
        pfnc::BayerRG16, pfnc::BayerGR16, pfnc::BayerGB16, pfnc::BayerBG16,
        pfnc::BayerRG12Packed, pfnc::BayerGR12Packed, pfnc::BayerGB12Packed, pfnc::BayerBG12Packed,
        pfnc::BayerRG10p, pfnc::BayerGR10p, pfnc::BayerGB10p, pfnc::BayerBG10p,
        pfnc::BayerRG12p, pfnc::BayerGR12p, pfnc::BayerGB12p, pfnc::BayerBG12p};

    constexpr std::array<uint32_t, 6> YCBCR{
        pfnc::YCbCr422_8, pfnc::YCbCr601_422_8, pfnc::YCbCr709_422_8,
        pfnc::YCbCr420_8_YY_CbCr_Semiplanar, pfnc::YCbCr601_420_8_YY_CbCr_Semiplanar, pfnc::YCbCr709_420_8_YY_CbCr_Semiplanar};

    template<typename T>
    std::error_code error_of(result<T> const& done)
    {
        if (done)
        {
            return {};
        }
        return done.error().code;
    }

    void require(bool condition, std::string_view message);

    // Loopback peers answer late on a loaded machine.
    constexpr gev::ControlOptions LOOPBACK_CONTROL{.timeout = 250ms, .retries = 2};

    // The pattern changes across 256-byte boundaries to expose misplaced packets.
    std::vector<uint8_t> pattern(std::size_t size);

    // Synthetic JPEG with marker-free entropy data and EOI. Three components add 55 bytes of markers.
    std::vector<uint8_t> jpeg_stream(uint16_t width, uint16_t height, uint8_t components, std::size_t entropy);

    gev::Socket open_socket();

    result<Frame> wait_ready(Stream& stream, nanoseconds timeout);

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

    Reads read_all(genapi::NodeMap const& map);

    // Reads and writes back the first limit nodes in XML order, ignoring errors.
    void exercise(genapi::NodeMap const& map, std::string_view xml, std::size_t limit);

    Frame frame_of(std::vector<uint8_t>& payload, uint32_t pixel_format, uint32_t width, uint32_t height, uint16_t padding_x = 0);

    std::vector<uint16_t> mosaic(processing::Format format, uint32_t width, uint32_t height, std::array<uint16_t, 3> rgb);

    std::vector<uint8_t> encode(std::vector<uint16_t> const& samples, std::size_t width, processing::Depth depth);

    struct Conversion
    {
        uint32_t pixel_format;
        uint32_t width;
        uint32_t height;
        processing::Settings settings;
    };

    constexpr uint32_t CONVERSION_WIDTH = 64;
    constexpr uint32_t CONVERSION_HEIGHT = 32;

    // For converters of CONVERSION_WIDTH x CONVERSION_HEIGHT: accepted conversions, and refused ones for every reason
    // the format, size and settings decide on the CPU or Vulkan. JPEG ones are all refused before decoding.
    std::vector<Conversion> conversions();

    // The conversion's frame over payload, resized to unpadded rows; 64 bytes, not an image, for JPEG.
    Frame frame_of(std::vector<uint8_t>& payload, Conversion const& conversion);

    // BayerRG8 lines on white: saturated yellow, one pixel wide at 45 degrees and two at 2:1 slope, then dark grey, one
    // pixel wide at -45 degrees.
    constexpr uint32_t THIN_LINES_WIDTH = 72;
    constexpr uint32_t THIN_LINES_HEIGHT = 24;
    std::vector<uint8_t> thin_lines();
    // The largest amount by which the BT.601 luma of an RGB8 conversion of thin_lines() falls below the drawn colours',
    // 2 pixels away from the edges.
    double darkest_on_thin_lines(std::vector<uint8_t> const& rgb);
    // The largest amount by which green exceeds red and blue in an RGB8 conversion of thin_lines() where it is grey, 2
    // pixels away from the edges.
    int greenest_on_thin_lines(std::vector<uint8_t> const& rgb);

    // The part of the spec after the transport: the node of "uvc:/dev/video0".
    std::string node_of(Discovered const& found);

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
