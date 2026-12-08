#ifndef KICKCAM_CAMERA_H
#define KICKCAM_CAMERA_H

#include <concepts>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "kickcam/Requests.h"
#include "kickcam/Device.h"
#include "kickcam/Error.h"
#include "kickcam/Opening.h"
#include "kickcam/Readiness.h"
#include "kickcam/Stream.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/gev/Device.h"
#include "kickcam/gev/Stream.h"

namespace kickcam
{
    // Features and register access shared by all camera transports.
    template<typename T>
    concept camera = requires(T& instance)
    {
        { instance.features() } -> std::same_as<genapi::NodeMap&>;
        { instance.device() } -> std::convertible_to<Device&>;
    };

    template<std::derived_from<Device> D>
    class BasicCamera
    {
    public:
        // Opens via D::open(args...) and parses the device XML. On Errc::invalid_xml, detail names the node and
        // construct.
        template<typename... Args>
        static result<BasicCamera, Error> open(Args&&... args)
        {
            auto device = D::open(std::forward<Args>(args)...);
            if (not device)
            {
                return std::unexpected(Error{device.error()});
            }
            return parse(std::move(*device));
        }

        // Uses the open device, such as one a finished Opening yields, and its XML. Errors are the same as for open().
        static result<BasicCamera, Error> parse(std::unique_ptr<D> device)
        {
            auto xml = device->xml();
            if (not xml)
            {
                return std::unexpected(Error{xml.error()});
            }
            return parse(std::move(device), *xml);
        }

        // Uses the open device and its caller-supplied XML. Errors are the same as for open().
        static result<BasicCamera, Error> parse(std::unique_ptr<D> device, std::string const& xml)
        {
            auto features = genapi::NodeMap::parse(xml, *device);
            if (not features)
            {
                return std::unexpected(Error{Errc::invalid_xml, std::move(features.error())});
            }
            // GigE Vision register access depends on the XML schema version (GenICam 2.0, appendix 3).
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

        D const& device() const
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

        Requests const& requests() const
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

        std::unique_ptr<D> device_; // features_ and requests_ borrow it: declared first, destroyed last
        genapi::NodeMap features_;
        std::unique_ptr<Requests> requests_; // on the heap: commands refer to it across moves of the camera
    };

    static_assert(camera<BasicCamera<Device>>);

    class VirtualDevice;

    struct CameraOptions
    {
        gev::ControlOptions gev_control{};
        gev::StreamOptions gev_stream{}; // packet_size: the largest to negotiate, capped by the route MTU; 0 for the MTU
    };

    // A camera of any transport, its stream and its bring-up. Single-threaded: drive it from the caller's loop. Its
    // destruction stops a running acquisition and, for GigE Vision, releases control.
    class AnyCamera
    {
    public:
        virtual ~AnyCamera() = default;

        // spec: "gev:<IPv4 address>", "u3v:<serial>", "uvc:<node or link>", "realsense:<node or link>",
        // "playerone:<node or port>" or "touptek:<node or port>". USB3 Vision, Player One and Touptek also take the
        // node, port or serial (and USB3 Vision the GUID), resolved to the USB node at each open. Errc::invalid_parameter
        // for a malformed spec, Errc::device_lost when no camera matches, else the backend's open errors. The opening
        // reads the XML and, for GigE Vision, takes control: Errc::access_denied if another application holds it.
        // GigE Vision, USB3 Vision and UVC openings finish on their first step.
        static result<std::unique_ptr<Opening<AnyCamera, Error>>, Error> open(std::string_view spec, CameraOptions const& options = {});

        // Over the caller's device, which must outlive the camera. The opening returns Errc::busy while the device does.
        static result<std::unique_ptr<Opening<AnyCamera, Error>>, Error> open(VirtualDevice& device, CameraOptions const& options = {});

        virtual genapi::NodeMap& features() = 0;
        virtual Device& device() = 0;
        virtual Requests& requests() = 0;

        // Write the features that shape the payload before start; size buffers from PayloadSize. Opens the stream,
        // queues the buffers, sets TLParamsLocked when present and executes AcquisitionStart. GigE Vision negotiates the
        // packet size first. A failure leaves the camera stopped. Starting a started camera asserts.
        virtual result<void> start(std::span<std::span<uint8_t> const> buffers) = 0;

        // Executes AcquisitionStop, clears TLParamsLocked and closes the stream, which returns the buffers. A failed
        // close keeps the stream and its buffers in use: stop again. Stopping a stopped camera does nothing.
        virtual result<void> stop() = 0;

        // The open stream between start and stop, else nullptr. Frames come from its wait(); queue them back on it.
        virtual Stream* stream() = 0;

        // Runs what is due without waiting: the GigE Vision heartbeat, then at most one request. Returns the heartbeat
        // error, or Errc::device_lost once a virtual device is lost; on Errc::timeout the device is likely gone:
        // abandon() before destruction.
        virtual result<void> step(steady_clock::time_point now = steady_clock::now()) = 0;

        // For a lost device: stop and destruction skip device writes beyond closing the stream.
        virtual void abandon() = 0;

        // The stream descriptors; due at the earliest of the stream, the heartbeat and the requests, and at once for a
        // lost virtual device. When it shows work, step() and drain the stream.
        friend Readiness readiness(AnyCamera const& camera);

    private:
        virtual Readiness current_readiness() const = 0;
    };

    static_assert(camera<AnyCamera>);
}

#endif
