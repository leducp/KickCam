#include "processing/Jpeg.h"

#include <turbojpeg.h>

#include <algorithm>
#include <bit>
#include <utility>

namespace kickcam::processing
{
    namespace
    {
        constexpr int SCAN_LIMIT = 100;
    }

    Jpeg::~Jpeg()
    {
        tj3Destroy(handle_);
    }

    bool Jpeg::available()
    {
        return true;
    }

    result<void> Jpeg::prepare(Frame const& frame, Settings const& settings)
    {
        if (handle_ == nullptr)
        {
            handle_ = tj3Init(TJINIT_DECOMPRESS);
            if (handle_ == nullptr)
            {
                return std::unexpected(std::make_error_code(std::errc::not_enough_memory));
            }
            tj3Set(handle_, TJPARAM_SCANLIMIT, SCAN_LIMIT);
        }
        int const header = tj3DecompressHeader(handle_, frame.buffer.data(), frame.size);
        result<void> configured = make_unexpected(Errc::protocol_error);
        if (header == 0 or tj3GetErrorCode(handle_) == TJERR_WARNING)
        {
            configured = configure(frame, settings);
        }
        if (header != 0 and not configured)
        {
            // A failed JPEG header leaves libjpeg-turbo inside the image, also when an earlier warning makes the error
            // read as TJERR_WARNING. Reset it before the next header.
            tj3Destroy(handle_);
            handle_ = nullptr;
        }
        return configured;
    }

    result<void> Jpeg::configure(Frame const& frame, Settings const& settings)
    {
        if (std::cmp_not_equal(tj3Get(handle_, TJPARAM_JPEGWIDTH), frame.width)
            or std::cmp_not_equal(tj3Get(handle_, TJPARAM_JPEGHEIGHT), frame.height))
        {
            return make_unexpected(Errc::out_of_range);
        }
        int const denominator = static_cast<int>(settings.scale);
        if (denominator != 1 and tj3Get(handle_, TJPARAM_LOSSLESS) == 1)
        {
            return make_unexpected(Errc::not_implemented);
        }
        tj3Set(handle_, TJPARAM_FASTDCT, static_cast<int>(settings.detail.fast_idct));
        if (tj3SetScalingFactor(handle_, tjscalingfactor{1, denominator}) != 0)
        {
            return make_unexpected(Errc::not_implemented);
        }
        width_ = scaled(frame.width, settings.scale);
        height_ = scaled(frame.height, settings.scale);
        return {};
    }

    result<void> Jpeg::decode(Frame const& frame, Settings const& settings, std::span<uint8_t> out)
    {
        if (auto read = prepare(frame, settings); not read)
        {
            return read;
        }
        int format = TJPF_RGB;
        if (settings.pixel_format == pfnc::BGR8)
        {
            format = TJPF_BGR;
        }
        tj3Set(handle_, TJPARAM_BOTTOMUP, static_cast<int>(settings.reverse_y));
        if (tj3Decompress8(handle_, frame.buffer.data(), frame.size, out.data(), 0, format) != 0
            and tj3GetErrorCode(handle_) != TJERR_WARNING)
        {
            return make_unexpected(Errc::protocol_error);
        }
        if (settings.reverse_x)
        {
            std::size_t const width = width_;
            for (std::size_t y = 0; y < height_; ++y)
            {
                uint8_t* const line = out.data() + y * width * 3;
                for (std::size_t x = 0; x < width / 2; ++x)
                {
                    std::swap_ranges(line + 3 * x, line + 3 * x + 3, line + 3 * (width - 1 - x));
                }
            }
        }
        return {};
    }

    result<void> Jpeg::decode(Frame const& frame, Settings const& settings)
    {
        if (auto read = prepare(frame, settings); not read)
        {
            return read;
        }
        int const subsampling = tj3Get(handle_, TJPARAM_SUBSAMP);
        int const colorspace = tj3Get(handle_, TJPARAM_COLORSPACE);
        if (subsampling == TJSAMP_UNKNOWN or (colorspace != TJCS_YCbCr and colorspace != TJCS_GRAY))
        {
            return make_unexpected(Errc::not_implemented);
        }
        int const width = static_cast<int>(width_);
        int const height = static_cast<int>(height_);
        std::size_t count = 3;
        if (subsampling == TJSAMP_GRAY)
        {
            count = 1;
        }
        std::array<std::size_t, 4> starts{};
        for (std::size_t i = 0; i < count; ++i)
        {
            int const component = static_cast<int>(i);
            stride_[i] = tj3YUVPlaneWidth(component, width, subsampling);
            std::size_t const size = tj3YUVPlaneSize(component, width, stride_[i], height, subsampling);
            if (stride_[i] <= 0 or size == 0)
            {
                return make_unexpected(Errc::protocol_error);
            }
            starts[i + 1] = starts[i] + size;
        }
        planes_.resize(starts[count]);
        std::array<unsigned char*, 3> planes{};
        for (std::size_t i = 0; i < count; ++i)
        {
            planes[i] = planes_.data() + starts[i];
        }
        if (tj3DecompressToYUVPlanes8(handle_, frame.buffer.data(), frame.size, planes.data(), stride_.data()) != 0
            and tj3GetErrorCode(handle_) != TJERR_WARNING)
        {
            return make_unexpected(Errc::protocol_error);
        }
        std::ranges::copy(planes, plane_.begin());
        shift_x_ = std::countr_zero(static_cast<unsigned>(tjMCUWidth[subsampling] / 8));
        shift_y_ = std::countr_zero(static_cast<unsigned>(tjMCUHeight[subsampling] / 8));
        return {};
    }

    void Jpeg::row(uint32_t y, bool reverse_x, uint8_t* line) const
    {
        uint8_t const* const luma = plane_[0] + std::size_t{y} * static_cast<std::size_t>(stride_[0]);
        std::size_t const chroma = (y >> shift_y_) * static_cast<std::size_t>(stride_[1]);
        for (std::size_t x = 0; x < width_; ++x)
        {
            std::size_t at = x;
            if (reverse_x)
            {
                at = width_ - 1 - x;
            }
            uint8_t* const pixel = line + 3 * at;
            pixel[0] = luma[x];
            pixel[1] = 128;
            pixel[2] = 128;
            if (plane_[1] != nullptr)
            {
                pixel[1] = plane_[1][chroma + (x >> shift_x_)];
                pixel[2] = plane_[2][chroma + (x >> shift_x_)];
            }
        }
    }

    Jpeg::Planes Jpeg::planes() const
    {
        return {plane_, stride_, shift_x_, shift_y_};
    }
}
