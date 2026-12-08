#include "processing/Jpeg.h"

namespace kickcam::processing
{
    Jpeg::~Jpeg() = default;

    result<void> Jpeg::decode(Frame const&, bool, bool, bool, std::span<uint8_t>)
    {
        return make_unexpected(Errc::not_implemented);
    }

    result<void> Jpeg::decode(Frame const&)
    {
        return make_unexpected(Errc::not_implemented);
    }

    void Jpeg::row(uint32_t, bool, uint8_t*) const
    {
    }

    result<void> Jpeg::header(Frame const&)
    {
        return make_unexpected(Errc::not_implemented);
    }

    Jpeg::Planes Jpeg::planes() const
    {
        return {};
    }

    void Jpeg::set_fast_dct(bool)
    {
    }

    void Jpeg::set_scale(Scale)
    {
    }
}
