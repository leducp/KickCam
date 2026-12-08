#include <arpa/inet.h>

#include <algorithm>
#include <cassert>
#include <concepts>
#include <cstdint>
#include <format>
#include <string>

#include "CameraOpening.h"
#include "kickcam/VirtualDevice.h"
#include "kickcam/gev/Network.h"
#if defined(__linux__)
#include "kickcam/playerone/Device.h"
#include "kickcam/playerone/Discovery.h"
#include "kickcam/playerone/Stream.h"
#include "kickcam/realsense/Device.h"
#include "kickcam/realsense/Stream.h"
#include "kickcam/touptek/Device.h"
#include "kickcam/touptek/Discovery.h"
#include "kickcam/touptek/Stream.h"
#include "kickcam/u3v/Device.h"
#include "kickcam/u3v/Discovery.h"
#include "kickcam/u3v/Stream.h"
#include "kickcam/uvc/Device.h"
#include "kickcam/uvc/Stream.h"
#endif

namespace kickcam
{
    namespace
    {
        result<uint32_t> route_mtu(gev::Ipv4 local)
        {
            auto all = gev::interfaces();
            if (not all)
            {
                return std::unexpected(all.error());
            }
            for (gev::Interface const& interface : *all)
            {
                for (gev::InterfaceAddress const& address : interface.addresses)
                {
                    if (address.address == local)
                    {
                        return interface.mtu;
                    }
                }
            }
            return make_unexpected(Errc::not_available);
        }

        result<std::unique_ptr<Stream>> open_stream(gev::Device& device, CameraOptions const& options)
        {
            auto mtu = route_mtu(device.local_address());
            if (not mtu)
            {
                return std::unexpected(mtu.error());
            }
            uint32_t largest = UINT16_MAX;
            if (options.gev_stream.packet_size != 0)
            {
                largest = options.gev_stream.packet_size;
            }
            gev::StreamOptions stream_options = options.gev_stream;
            stream_options.packet_size = 0;
            auto stream = gev::Stream::open(device, stream_options);
            if (not stream)
            {
                return std::unexpected(stream.error());
            }
            auto negotiated = (*stream)->negotiate_packet_size(static_cast<uint16_t>(std::min(*mtu, largest)));
            if (not negotiated)
            {
                return std::unexpected(negotiated.error());
            }
            return std::move(*stream);
        }

        // The caller's virtual device, which outlives the camera.
        class BorrowedDevice final : public Device
        {
        public:
            BorrowedDevice(VirtualDevice& device)
                : device{device}
            {
            }

            result<std::string> xml() override
            {
                return device.xml();
            }

            steady_clock::time_point ready_at() const override
            {
                return device.ready_at();
            }

            result<void> read(uint64_t address, std::span<uint8_t> data) override
            {
                return device.read(address, data);
            }

            result<void> write(uint64_t address, std::span<uint8_t const> data) override
            {
                return device.write(address, data);
            }

            VirtualDevice& device;
        };

        result<std::unique_ptr<Stream>> open_stream(BorrowedDevice& device, CameraOptions const&)
        {
            return VirtualStream::open(device.device);
        }

#if defined(__linux__)
        result<std::unique_ptr<Stream>> open_stream(u3v::Device& device, CameraOptions const&)
        {
            return u3v::Stream::open(device);
        }

        result<std::unique_ptr<Stream>> open_stream(uvc::Device& device, CameraOptions const&)
        {
            return uvc::Stream::open(device);
        }

        result<std::unique_ptr<Stream>> open_stream(realsense::Device& device, CameraOptions const&)
        {
            return realsense::Stream::open(device);
        }

        result<std::unique_ptr<Stream>> open_stream(playerone::Device& device, CameraOptions const&)
        {
            return playerone::Stream::open(device);
        }

        result<std::unique_ptr<Stream>> open_stream(touptek::Device& device, CameraOptions const&)
        {
            return touptek::Stream::open(device);
        }
#endif

        template<typename D>
        class TypedCamera final : public AnyCamera
        {
        public:
            TypedCamera(BasicCamera<D> camera, CameraOptions const& options)
                : camera_{std::move(camera)}
                , options_{options}
            {
            }

            ~TypedCamera() override
            {
                static_cast<void>(stop());
            }

            TypedCamera(TypedCamera const&) = delete;
            TypedCamera& operator=(TypedCamera const&) = delete;

            genapi::NodeMap& features() override
            {
                return camera_.features();
            }

            Device& device() override
            {
                return camera_.device();
            }

            Requests& requests() override
            {
                return camera_.requests();
            }

            result<void> start(std::span<std::span<uint8_t> const> buffers) override
            {
                assert(stream_ == nullptr);
                // TLParamsLocked locks GevSCPSPacketSize: GigE Vision negotiates before. u3v::Stream reads the payload
                // sizes at open: lock before.
                if constexpr (not GIGE)
                {
                    if (auto locked = lock(1); not locked)
                    {
                        return locked;
                    }
                }
                auto stream = open_stream(camera_.device(), options_);
                if (not stream)
                {
                    static_cast<void>(lock(0));
                    return std::unexpected(stream.error());
                }
                stream_ = std::move(*stream);
                for (std::span<uint8_t> buffer : buffers)
                {
                    stream_->queue(buffer);
                }
                result<void> started{};
                if constexpr (GIGE)
                {
                    started = lock(1);
                }
                if (started)
                {
                    started = execute("AcquisitionStart");
                }
                if (not started)
                {
                    static_cast<void>(stop());
                }
                return started;
            }

            result<void> stop() override
            {
                if (stream_ == nullptr)
                {
                    return {};
                }
                result<void> stopped{};
                if (not abandoned_)
                {
                    stopped = execute("AcquisitionStop");
                    auto unlocked = lock(0);
                    if (stopped)
                    {
                        stopped = unlocked;
                    }
                }
                auto closed = stream_->close();
                if (not closed)
                {
                    return closed;
                }
                stream_.reset();
                return stopped;
            }

            Stream* stream() override
            {
                return stream_.get();
            }

            result<void> step(steady_clock::time_point now) override
            {
                if constexpr (GIGE)
                {
                    gev::Device& device = camera_.device();
                    if (device.has_control())
                    {
                        if (auto alive = device.heartbeat(); not alive)
                        {
                            return alive;
                        }
                    }
                }
                if constexpr (VIRTUAL)
                {
                    if (camera_.device().device.lost())
                    {
                        return make_unexpected(Errc::device_lost);
                    }
                }
                camera_.requests().step(now);
                return {};
            }

            void abandon() override
            {
                abandoned_ = true;
                if constexpr (GIGE)
                {
                    camera_.device().abandon();
                }
            }

        private:
            static constexpr bool GIGE = std::same_as<D, gev::Device>;
            static constexpr bool VIRTUAL = std::same_as<D, BorrowedDevice>;

            Readiness current_readiness() const override
            {
                Readiness ready = readiness(camera_.requests());
                if constexpr (GIGE)
                {
                    ready.due = std::min(ready.due, readiness(camera_.device()).due);
                }
                if constexpr (VIRTUAL)
                {
                    if (camera_.device().device.lost())
                    {
                        ready.due = steady_clock::time_point::min();
                    }
                }
                if (stream_ != nullptr)
                {
                    Readiness const streaming = readiness(*stream_);
                    ready.fds = streaming.fds;
                    ready.due = std::min(ready.due, streaming.due);
                }
                return ready;
            }

            result<void> lock(int64_t value)
            {
                auto* locked = camera_.features().template get<genapi::Integer>("TLParamsLocked");
                if (locked == nullptr or not locked->access().transform(genapi::writable).value_or(false))
                {
                    return {};
                }
                return locked->set(value);
            }

            result<void> execute(char const* name)
            {
                auto* command = camera_.features().template get<genapi::Command>(name);
                if (command == nullptr)
                {
                    return make_unexpected(Errc::not_available);
                }
                return command->execute();
            }

            BasicCamera<D> camera_;
            CameraOptions options_;
            std::unique_ptr<Stream> stream_; // after camera_: closed before its device
            bool abandoned_{false};
        };

        template<typename D>
        result<std::unique_ptr<AnyCamera>, Error> make_camera(std::unique_ptr<D> device, std::string const& xml,
                                                              CameraOptions const& options)
        {
            if constexpr (std::same_as<D, gev::Device>)
            {
                if (auto taken = device->take_control(false); not taken)
                {
                    return std::unexpected(Error{taken.error(), "take control"});
                }
            }
            auto camera = BasicCamera<D>::parse(std::move(device), xml);
            if (not camera)
            {
                return std::unexpected(camera.error());
            }
            return std::make_unique<TypedCamera<D>>(std::move(*camera), options);
        }

        // Holds either the backend's opening or its open device.
        template<typename D>
        class DeviceOpening final : public Opening<AnyCamera, Error>
        {
        public:
            DeviceOpening(std::unique_ptr<Opening<D>> opening, std::unique_ptr<D> device, CameraOptions const& options)
                : opening_{std::move(opening)}
                , device_{std::move(device)}
                , options_{options}
            {
            }

            result<std::unique_ptr<AnyCamera>, Error> step() override
            {
                if (opening_ != nullptr)
                {
                    auto device = opening_->step();
                    if (not device)
                    {
                        return std::unexpected(Error{device.error()});
                    }
                    opening_.reset();
                    device_ = std::move(*device);
                }
                assert(device_ != nullptr);
                auto xml = device_->xml();
                if (not xml)
                {
                    return std::unexpected(Error{xml.error()}); // the device stays for the next step after Errc::busy
                }
                return make_camera(std::move(device_), *xml, options_);
            }

            steady_clock::time_point ready_at() const override
            {
                if (opening_ != nullptr)
                {
                    return opening_->ready_at();
                }
                if (device_ != nullptr)
                {
                    return device_->ready_at();
                }
                return steady_clock::time_point::min();
            }

        private:
            std::unique_ptr<Opening<D>> opening_;
            std::unique_ptr<D> device_;
            CameraOptions options_;
        };

        template<typename T>
        result<std::unique_ptr<Opening<AnyCamera, Error>>, Error> opening_of(result<std::unique_ptr<T>> opened, std::string_view spec,
                                                                          CameraOptions const& options)
        {
            if (not opened)
            {
                return std::unexpected(Error{opened.error(), std::string{spec}});
            }
            return camera_opening(std::move(*opened), options);
        }

    }

    template<typename D>
    std::unique_ptr<Opening<AnyCamera, Error>> camera_opening(std::unique_ptr<Opening<D>> opening, CameraOptions const& options)
    {
        return std::make_unique<DeviceOpening<D>>(std::move(opening), nullptr, options);
    }

    template<typename D>
    std::unique_ptr<Opening<AnyCamera, Error>> camera_opening(std::unique_ptr<D> device, CameraOptions const& options)
    {
        return std::make_unique<DeviceOpening<D>>(nullptr, std::move(device), options);
    }

    template std::unique_ptr<Opening<AnyCamera, Error>> camera_opening(std::unique_ptr<gev::Device>, CameraOptions const&);
#if defined(__linux__)
    template std::unique_ptr<Opening<AnyCamera, Error>> camera_opening(std::unique_ptr<u3v::Device>, CameraOptions const&);
    template std::unique_ptr<Opening<AnyCamera, Error>> camera_opening(std::unique_ptr<uvc::Device>, CameraOptions const&);
    template std::unique_ptr<Opening<AnyCamera, Error>> camera_opening(std::unique_ptr<Opening<realsense::Device>>,
                                                                    CameraOptions const&);
    template std::unique_ptr<Opening<AnyCamera, Error>> camera_opening(std::unique_ptr<Opening<playerone::Device>>,
                                                                    CameraOptions const&);
    template std::unique_ptr<Opening<AnyCamera, Error>> camera_opening(std::unique_ptr<Opening<touptek::Device>>,
                                                                    CameraOptions const&);
#endif

    result<std::unique_ptr<Opening<AnyCamera, Error>>, Error> AnyCamera::open(std::string_view spec, CameraOptions const& options)
    {
        std::size_t const colon = spec.find(':');
        if (colon == std::string_view::npos or colon + 1 == spec.size())
        {
            return std::unexpected(Error{make_error_code(Errc::invalid_parameter),
                                         std::format("{}: expected <transport>:<camera>", spec)});
        }
        std::string_view const transport = spec.substr(0, colon);
        std::string const wanted{spec.substr(colon + 1)};
        if (transport == "gev")
        {
            gev::Endpoint endpoint;
            if (::inet_pton(AF_INET, wanted.c_str(), endpoint.address.bytes.data()) != 1)
            {
                return std::unexpected(Error{make_error_code(Errc::invalid_parameter),
                                             std::format("{}: {} is not an IPv4 address", spec, wanted)});
            }
            return opening_of(gev::Device::open(endpoint, options.gev_control), spec, options);
        }
#if defined(__linux__)
        auto const node = [](auto const& found) { return found.id; };
        if (transport == "uvc")
        {
            return opening_of(uvc::Device::open(wanted), spec, options);
        }
        if (transport == "realsense")
        {
            return opening_of(realsense::Device::open(wanted), spec, options);
        }
        if (transport == "u3v")
        {
            return opening_of(u3v::find(wanted).transform(node).and_then(u3v::Device::open), spec, options);
        }
        if (transport == "playerone")
        {
            return opening_of(playerone::find(wanted).transform(node).and_then(playerone::Device::open), spec, options);
        }
        if (transport == "touptek")
        {
            return opening_of(touptek::find(wanted).transform(node).and_then(touptek::Device::open), spec, options);
        }
#endif
        return std::unexpected(Error{make_error_code(Errc::invalid_parameter),
                                     std::format("{}: unknown transport {}, expected gev, u3v, uvc, realsense, playerone or touptek",
                                                 spec, transport)});
    }

    result<std::unique_ptr<Opening<AnyCamera, Error>>, Error> AnyCamera::open(VirtualDevice& device, CameraOptions const& options)
    {
        return camera_opening(std::make_unique<BorrowedDevice>(device), options);
    }

    Readiness readiness(AnyCamera const& camera)
    {
        return camera.current_readiness();
    }
}
