#include "Jpeg.h"

namespace kickcam::viewer
{
    JpegDecoder::~JpegDecoder() = default;

    result<void, std::string> JpegDecoder::decode(Frame const&, std::vector<uint8_t>&)
    {
        return std::unexpected(std::string{"JPEG: not decoded on this platform"});
    }
}
