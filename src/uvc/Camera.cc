#include "kickcam/Error.h"
#include "kickcam/uvc/Camera.h"

namespace kickcam::uvc
{
    result<Camera, Error> Camera::open(std::string_view id)
    {
        auto device = Device::open(id);
        if (not device)
        {
            return std::unexpected(Error{device.error()});
        }
        auto xml = (*device)->xml();
        if (not xml)
        {
            return std::unexpected(Error{xml.error()});
        }
        auto features = genapi::NodeMap::parse(*xml, **device);
        if (not features)
        {
            return std::unexpected(Error{Errc::invalid_xml, std::move(features.error())});
        }
        return Camera{std::move(*device), std::move(*features)};
    }

    Camera::Camera(std::unique_ptr<Device> device, genapi::NodeMap features)
        : device_{std::move(device)}
        , features_{std::move(features)}
    {
    }

    Device& Camera::device()
    {
        return *device_;
    }

    genapi::NodeMap& Camera::features()
    {
        return features_;
    }
}
