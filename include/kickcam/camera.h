#ifndef KICKCAM_CAMERA_H
#define KICKCAM_CAMERA_H

#include <concepts>
#include <memory>
#include <string>
#include <utility>

#include "kickcam/Requests.h"
#include "kickcam/Device.h"
#include "kickcam/Error.h"
#include "kickcam/genapi/NodeMap.h"

namespace kickcam
{
    // What a camera of every transport offers: its features, and the device they are read and written through.
    template<typename T>
    concept camera = requires(T& instance)
    {
        { instance.features() } -> std::same_as<genapi::NodeMap&>;
        { instance.device() } -> std::convertible_to<Device&>;
    };

    // A device with its features: the usual sequence of the low layer, written once for every transport.
    template<std::derived_from<Device> D>
    class BasicCamera
    {
    public:
        // Opens the device with D::open(args...), reads and parses its XML. Fails with Errc::invalid_xml when the XML
        // does not parse, the detail naming the node and construct.
        template<typename... Args>
        static result<BasicCamera, Error> open(Args&&... args)
        {
            auto device = D::open(std::forward<Args>(args)...);
            if (not device)
            {
                return std::unexpected(Error{device.error()});
            }
            auto xml = (*device)->xml();
            if (not xml)
            {
                return std::unexpected(Error{xml.error()});
            }
            return parse(std::move(*device), *xml);
        }

        // Parses xml, the device's XML as read by the caller, against the open device. Fails as open().
        static result<BasicCamera, Error> parse(std::unique_ptr<D> device, std::string const& xml)
        {
            auto features = genapi::NodeMap::parse(xml, *device);
            if (not features)
            {
                return std::unexpected(Error{Errc::invalid_xml, std::move(features.error())});
            }
            // A GigE Vision device moves 4-byte registers by the XML's schema version.
            if constexpr (requires { device->set_schema_version(features->schema_version()); })
            {
                device->set_schema_version(features->schema_version());
            }
            return BasicCamera{std::move(device), std::move(*features)};
        }

        D& device()
        {
            return *device_;
        }

        genapi::NodeMap& features()
        {
            return features_;
        }

        // The queue of feature accesses driven from the caller's loop; features() bypasses it. Requests on it are
        // destroyed before the camera.
        Requests& requests()
        {
            return *requests_;
        }

    private:
        BasicCamera(std::unique_ptr<D> device, genapi::NodeMap features)
            : device_{std::move(device)}
            , features_{std::move(features)}
            , requests_{std::make_unique<Requests>(*device_)}
        {
        }

        std::unique_ptr<D> device_; // declared first: features_ and requests_ refer to it
        genapi::NodeMap features_;
        std::unique_ptr<Requests> requests_; // on the heap: commands refer to it across moves of the camera
    };

    static_assert(camera<BasicCamera<Device>>);
}

#endif
