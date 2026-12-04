#include "kickcam/Error.h"
#include "kickcam/gev/Camera.h"

namespace kickcam::gev
{
    std::expected<Camera, std::error_code> Camera::open(Endpoint endpoint, ControlOptions options)
    {
        auto device = Device::open(endpoint, options);
        if (not device)
        {
            return std::unexpected(device.error());
        }
        auto xml = (*device)->xml();
        if (not xml)
        {
            return std::unexpected(xml.error());
        }
        auto features = genapi::NodeMap::parse(*xml, **device);
        if (not features)
        {
            return make_unexpected(Errc::invalid_xml);
        }
        (*device)->set_schema_version(features->schema_version());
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
