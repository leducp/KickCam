#ifndef KICKCAM_TOOLS_VIEWER_JPEG_H
#define KICKCAM_TOOLS_VIEWER_JPEG_H

#include <cstdint>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"

namespace kickcam::viewer
{
    // Decodes JPEG frames, as MJPEG cameras send them: a frame without Huffman tables takes the standard ones.
    class JpegDecoder
    {
    public:
        JpegDecoder() = default;
        ~JpegDecoder();

        JpegDecoder(JpegDecoder const&) = delete;
        JpegDecoder& operator=(JpegDecoder const&) = delete;

        // Decodes the frame's payload into width * height RGB8 pixels. Fails when the image is not of the frame's
        // dimensions; a damaged image, which the decoder only warns about, still decodes. A failure does not affect the
        // next frames.
        result<void, std::string> decode(Frame const& frame, std::vector<uint8_t>& rgb);

    private:
        [[maybe_unused]] void* handle_{nullptr}; // unused where JPEG is unavailable
    };
}

#endif
