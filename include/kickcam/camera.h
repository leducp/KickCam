#ifndef KICKCAM_CAMERA_H
#define KICKCAM_CAMERA_H

#include <algorithm>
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
#include "kickcam/playerone/Stream.h"
#include "kickcam/realsense/Device.h"
#include "kickcam/touptek/Stream.h"
#include "kickcam/u3v/Stream.h"
#include "kickcam/uvc/Device.h"

namespace kickcam
{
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
        // Each step calls xml() once. Repeat on Errc::again, also returned for a busy device. Errc::invalid_xml carries
        // parse details.
        static std::unique_ptr<Opening<BasicCamera>> opening(std::unique_ptr<D> device)
        {
            return std::make_unique<Parsing>(std::move(device));
        }

        // Takes ownership of the device. Call with its XML.
        static result<BasicCamera> parse(std::unique_ptr<D> device, std::string const& xml)
        {
            auto features = genapi::NodeMap::parse(xml, *device);
            if (not features)
            {
                return std::unexpected(std::move(features.error()));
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

        // Direct feature access bypasses the queue. Destroy requests before the camera.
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

        class Parsing final : public Opening<BasicCamera>
        {
        public:
            Parsing(std::unique_ptr<D> device)
                : device_{std::move(device)}
            {
            }

            result<std::unique_ptr<BasicCamera>> step() override
            {
                auto xml = device_->xml();
                if (not xml)
                {
                    if (xml.error() == Errc::busy)
                    {
                        retry_at_ = retry_at(*device_, steady_clock::now());
                        return make_unexpected(Errc::again);
                    }
                    return std::unexpected(Error{xml.error()});
                }
                return parse(std::move(device_), *xml).transform([](BasicCamera&& camera)
                {
                    return std::make_unique<BasicCamera>(std::move(camera));
                });
            }

            steady_clock::time_point ready_at() const override
            {
                if (device_ == nullptr)
                {
                    return steady_clock::time_point::min();
                }
                return std::max(device_->ready_at(), retry_at_);
            }

        private:
            std::unique_ptr<D> device_;
            steady_clock::time_point retry_at_{steady_clock::time_point::min()};
        };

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
        u3v::StreamOptions u3v_stream{};
        playerone::StreamOptions playerone_stream{};
        touptek::StreamOptions touptek_stream{};
        milliseconds gev_discovery{1s}; // broadcast window of a gev: spec that names a MAC, serial number or user name
    };

    // Drive the camera from one thread. Destruction stops acquisition and releases GigE Vision control.
    class AnyCamera
    {
    public:
        virtual ~AnyCamera() = default;

        // <transport>:<id>, the transport one of gev, uvc, realsense, u3v, playerone and touptek. A node path or a gev:
        // <IPv4>[:<port>][%<interface>] opens at once; any other id resolves through find(), a GigE Vision one with a
        // broadcast for options.gev_discovery. Invalid specs return Errc::invalid_parameter, no match Errc::device_lost.
        // The opening reads XML and takes nonexclusive GigE control (Errc::access_denied if already held).
        // "fake:" opens a camera rendering test patterns and "fake:<directory>" one playing back the PPM or PGM images
        // in it, loaded at once: Errc::device_lost when it is not a directory, Errc::invalid_parameter naming the file.
        static result<std::unique_ptr<Opening<AnyCamera>>> open(std::string_view spec, CameraOptions const& options = {});

        // The caller's device must outlive the camera. Its busy state also applies to the opening.
        static result<std::unique_ptr<Opening<AnyCamera>>> open(VirtualDevice& device, CameraOptions const& options = {});

        // A device the caller opened, such as one found on a chosen interface. The opening is the one open(spec) returns.
        static std::unique_ptr<Opening<AnyCamera>> open(std::unique_ptr<gev::Device> device, CameraOptions const& options = {});
#if defined(__linux__)
        static std::unique_ptr<Opening<AnyCamera>> open(std::unique_ptr<u3v::Device> device, CameraOptions const& options = {});
        static std::unique_ptr<Opening<AnyCamera>> open(std::unique_ptr<uvc::Device> device, CameraOptions const& options = {});
        static std::unique_ptr<Opening<AnyCamera>> open(std::unique_ptr<Opening<realsense::Device>> device, CameraOptions const& options = {});
        static std::unique_ptr<Opening<AnyCamera>> open(std::unique_ptr<Opening<playerone::Device>> device, CameraOptions const& options = {});
        static std::unique_ptr<Opening<AnyCamera>> open(std::unique_ptr<Opening<touptek::Device>> device, CameraOptions const& options = {});
#endif

        virtual genapi::NodeMap& features() = 0;
        virtual Device& device() = 0;
        virtual Requests& requests() = 0;

        // Begins a start that step() runs. Size buffers from PayloadSize after setting the format; the spans are copied,
        // the memory must outlive the stream. GigE negotiates packet size before locking TLParamsLocked. Starting a
        // camera that is not stopped asserts. More than MAX_QUEUED_BUFFERS buffers fail the start with Errc::out_of_range.
        virtual void start(std::span<std::span<uint8_t> const> buffers) = 0;

        // Begins a stop that step() runs: AcquisitionStop, stream close, then TLParamsLocked cleared. Cancels a start
        // under way. Does nothing on a stopped or stopping camera.
        virtual void stop() = 0;

        // Available only after start succeeds and before stop begins. Queue used buffers back on this stream.
        virtual Stream* stream() = 0;

        // A stream without buffers or acquisition, for a caller that starts acquisition through the features, such as
        // gev::Bridge. GigE Vision keeps the device's packet size. Opening one while started asserts.
        virtual result<std::unique_ptr<Stream>> open_stream() = 0;

        // During a start or stop, runs one phase of it: Errc::again until it ends, then its failure once cleanup is
        // done. A failed close returns its error and keeps the stream, buffers and lock for the next step. Otherwise
        // services the GigE heartbeat before one queued request. Returns heartbeat errors, or Errc::device_lost for a
        // lost virtual device after failing its requests. Call abandon() if the device has stopped answering.
        virtual result<void> step(steady_clock::time_point now = steady_clock::now()) = 0;

        // For a lost device: stop and destruction skip device writes beyond closing the stream. Queued and later
        // requests fail with Errc::device_lost.
        virtual void abandon() = 0;

        // Includes stream descriptors, packet negotiation, heartbeat and request deadlines. A lost virtual device is
        // due immediately. During a start or stop, due when its next phase can run.
        friend Readiness readiness(AnyCamera const& camera);

    private:
        virtual Readiness current_readiness() const = 0;
    };

    static_assert(camera<AnyCamera>);
}

#endif
