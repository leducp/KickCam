#include "Jpeg.h"

#include <turbojpeg.h>

#include <format>
#include <string>
#include <utility>

namespace kickcam::viewer
{
    JpegDecoder::~JpegDecoder()
    {
        tj3Destroy(handle_);
    }

    result<void, std::string> JpegDecoder::decode(Frame const& frame, std::vector<uint8_t>& rgb)
    {
        if (handle_ == nullptr)
        {
            handle_ = tj3Init(TJINIT_DECOMPRESS);
            if (handle_ == nullptr)
            {
                return std::unexpected(std::string{"JPEG: cannot create a decoder"});
            }
        }
        if (tj3DecompressHeader(handle_, frame.buffer.data(), frame.size) != 0)
        {
            // libjpeg-turbo stays inside the failed header: every later header would fail ("two SOF markers").
            std::string error = std::format("JPEG: {}", tj3GetErrorStr(handle_));
            tj3Destroy(handle_);
            handle_ = nullptr;
            return std::unexpected(error);
        }
        int const width = tj3Get(handle_, TJPARAM_JPEGWIDTH);
        int const height = tj3Get(handle_, TJPARAM_JPEGHEIGHT);
        if (std::cmp_not_equal(width, frame.width) or std::cmp_not_equal(height, frame.height))
        {
            return std::unexpected(std::format("JPEG: a {}x{} image in a {}x{} frame", width, height, frame.width, frame.height));
        }
        rgb.resize(std::size_t{frame.width} * frame.height * 3);
        if (tj3Decompress8(handle_, frame.buffer.data(), frame.size, rgb.data(), 0, TJPF_RGB) != 0
            and tj3GetErrorCode(handle_) != TJERR_WARNING)
        {
            return std::unexpected(std::format("JPEG: {}", tj3GetErrorStr(handle_)));
        }
        return {};
    }
}
