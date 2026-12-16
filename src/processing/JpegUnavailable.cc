#include "processing/Jpeg.h"

namespace kickcam::processing
{
    Jpeg::~Jpeg() = default;

    bool Jpeg::available()
    {
        return false;
    }

    result<void> Jpeg::decode(Frame const&, Settings const&, std::span<uint8_t>)
    {
        return make_unexpected(Errc::not_implemented);
    }

    result<void> Jpeg::decode(Frame const&, Settings const&)
    {
        return make_unexpected(Errc::not_implemented);
    }

    void Jpeg::row(uint32_t, bool, uint8_t*) const
    {
    }

    Jpeg::Planes Jpeg::planes() const
    {
        return {};
    }
}
