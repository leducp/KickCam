#include <arpa/inet.h>

#include <algorithm>
#include <cassert>
#include <concepts>
#include <cstdint>
#include <format>
#include <optional>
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

        result<uint16_t> packet_limit(gev::Device& device, CameraOptions const& options)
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
            return static_cast<uint16_t>(std::min(*mtu, largest));
        }

        result<std::unique_ptr<Stream>> stream_of(gev::Device& device, CameraOptions const& options)
        {
            gev::StreamOptions stream_options = options.gev_stream;
            stream_options.packet_size = 0;
            return gev::Stream::open(device, stream_options).transform([](std::unique_ptr<gev::Stream>&& stream)
            {
                return std::unique_ptr<Stream>{std::move(stream)};
            });
        }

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

        result<std::unique_ptr<Stream>> stream_of(BorrowedDevice& device, CameraOptions const&)
        {
            return VirtualStream::open(device.device);
        }

#if defined(__linux__)
        result<std::unique_ptr<Stream>> stream_of(u3v::Device& device, CameraOptions const& options)
        {
            return u3v::Stream::open(device, options.u3v_stream);
        }

        result<std::unique_ptr<Stream>> stream_of(uvc::Device& device, CameraOptions const&)
        {
            return uvc::Stream::open(device);
        }

        result<std::unique_ptr<Stream>> stream_of(realsense::Device& device, CameraOptions const&)
        {
            return realsense::Stream::open(device);
        }

        result<std::unique_ptr<Stream>> stream_of(playerone::Device& device, CameraOptions const& options)
        {
            return playerone::Stream::open(device, options.playerone_stream);
        }

        result<std::unique_ptr<Stream>> stream_of(touptek::Device& device, CameraOptions const& options)
        {
            return touptek::Stream::open(device, options.touptek_stream);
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

            // Destruction cannot be stepped: it runs what is left of a start or stop.
            ~TypedCamera() override
            {
                destroying_ = true;
                for (auto stopped = stop(); not stopped and stopped.error() == Errc::again; stopped = stop())
                {
                }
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
                assert(phase_ != Phase::started and phase_ != Phase::stopping);
                if (phase_ == Phase::stopped)
                {
                    phase_ = Phase::locking;
                    failure_ = {};
                }
                Phase const from = phase_;
                result<void> done{};
                switch (phase_)
                {
                    case Phase::locking:
                    {
                        // GigE needs unlocked parameters to negotiate. USB3 Vision needs them locked at stream open.
                        if constexpr (not GIGE)
                        {
                            done = lock(1);
                        }
                        phase_ = Phase::opening;
                        break;
                    }
                    case Phase::opening:
                    {
                        if constexpr (GIGE)
                        {
                            auto limit = packet_limit(camera_.device(), options_);
                            if (not limit)
                            {
                                done = std::unexpected(limit.error());
                                break;
                            }
                            packet_limit_ = *limit;
                        }
                        auto stream = stream_of(camera_.device(), options_);
                        if (not stream)
                        {
                            done = std::unexpected(stream.error());
                            break;
                        }
                        stream_ = std::move(*stream);
                        for (std::span<uint8_t> buffer : buffers)
                        {
                            stream_->queue(buffer);
                        }
                        phase_ = Phase::negotiating;
                        if constexpr (not GIGE)
                        {
                            phase_ = Phase::acquiring;
                        }
                        break;
                    }
                    case Phase::negotiating:
                    {
                        if constexpr (GIGE)
                        {
                            auto negotiated = static_cast<gev::Stream&>(*stream_).negotiate_packet_size(packet_limit_);
                            if (not negotiated and negotiated.error() == Errc::again)
                            {
                                retry_at_ = steady_clock::time_point::max();
                                return make_unexpected(Errc::again);
                            }
                            done = negotiated.transform([](uint16_t) {});
                        }
                        phase_ = Phase::locking_after;
                        break;
                    }
                    case Phase::locking_after:
                    {
                        if constexpr (GIGE)
                        {
                            done = lock(1);
                        }
                        phase_ = Phase::acquiring;
                        break;
                    }
                    case Phase::acquiring:
                    {
                        done = execute("AcquisitionStart");
                        if (done)
                        {
                            phase_ = Phase::started;
                            retry_at_ = steady_clock::time_point::min();
                            return {};
                        }
                        break;
                    }
                    case Phase::unlocking:
                    case Phase::closing:
                    {
                        return stop_step();
                    }
                    default:
                    {
                        break;
                    }
                }
                if (busy(done, from))
                {
                    return make_unexpected(Errc::again);
                }
                if (not done)
                {
                    failure_ = done.error();
                    phase_ = Phase::closing;
                }
                return make_unexpected(Errc::again);
            }

            result<void> stop() override
            {
                if (phase_ == Phase::stopped)
                {
                    return {};
                }
                if (phase_ == Phase::started)
                {
                    phase_ = Phase::stopping;
                    failure_ = {};
                }
                else if (phase_ < Phase::stopping)
                {
                    phase_ = Phase::closing;
                }
                return stop_step();
            }

            Stream* stream() override
            {
                if (phase_ != Phase::started)
                {
                    return nullptr;
                }
                return stream_.get();
            }

            result<std::unique_ptr<Stream>> open_stream() override
            {
                assert(stream_ == nullptr);
                return stream_of(camera_.device(), options_);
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
                        camera_.requests().lose();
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
                camera_.requests().lose();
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
                if (phase_ == Phase::negotiating)
                {
                    ready.due = std::min(ready.due, retry_at_);
                }
                else if (phase_ != Phase::stopped and phase_ != Phase::started)
                {
                    ready.due = retry_at_;
                }
                return ready;
            }

            result<void> stop_step()
            {
                Phase const from = phase_;
                result<void> done{};
                switch (phase_)
                {
                    case Phase::stopping:
                    {
                        if (not abandoned_)
                        {
                            done = execute("AcquisitionStop");
                        }
                        phase_ = Phase::closing;
                        break;
                    }
                    case Phase::closing:
                    {
                        // A failed close can leave USB transfers in flight: the parameters stay locked until it succeeds.
                        if (stream_ != nullptr)
                        {
                            if (auto closed = stream_->close(); not closed)
                            {
                                return closed;
                            }
                            stream_.reset();
                        }
                        phase_ = Phase::unlocking;
                        break;
                    }
                    case Phase::unlocking:
                    {
                        if (not abandoned_)
                        {
                            done = lock(0);
                        }
                        phase_ = Phase::stopped;
                        break;
                    }
                    default:
                    {
                        assert(false);
                        break;
                    }
                }
                if (busy(done, from))
                {
                    return make_unexpected(Errc::again);
                }
                if (not done and not failure_.code)
                {
                    failure_ = done.error();
                }
                if (phase_ != Phase::stopped)
                {
                    return make_unexpected(Errc::again);
                }
                if (failure_.code)
                {
                    return std::unexpected(std::exchange(failure_, {}));
                }
                return {};
            }

            result<void> lock(int64_t value)
            {
                auto* locked = camera_.features().template get<genapi::Integer>("TLParamsLocked");
                if (locked == nullptr)
                {
                    return {};
                }
                auto access = locked->access();
                if (not access)
                {
                    return std::unexpected(access.error());
                }
                if (not genapi::writable(*access))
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

            // Phases before stopping can be cancelled by stop().
            enum class Phase
            {
                stopped,
                locking,
                opening,
                negotiating,
                locking_after,
                acquiring,
                started,
                stopping,
                closing,
                unlocking,
            };

            // A busy device repeats the phase when it accepts again. The destructor cannot wait: there it fails.
            bool busy(result<void> const& done, Phase from)
            {
                retry_at_ = steady_clock::time_point::min();
                if (done or done.error() != Errc::busy or destroying_)
                {
                    return false;
                }
                phase_ = from;
                retry_at_ = retry_at(camera_.device(), steady_clock::now());
                return true;
            }

            BasicCamera<D> camera_;
            CameraOptions options_;
            std::unique_ptr<Stream> stream_; // after camera_: closed before its device
            Phase phase_{Phase::stopped};
            Error failure_;  // of the start or stop under way
            uint16_t packet_limit_{0};
            // When the phase is due: after a busy answer, or max while the stream's packet negotiation decides.
            steady_clock::time_point retry_at_{steady_clock::time_point::min()};
            bool abandoned_{false};
            bool destroying_{false};
        };

        template<typename D>
        class DeviceOpening final : public Opening<AnyCamera>
        {
        public:
            DeviceOpening(std::unique_ptr<Opening<D>> opening, std::unique_ptr<D> device, CameraOptions const& options)
                : opening_{std::move(opening)}
                , device_{std::move(device)}
                , options_{options}
            {
            }

            result<std::unique_ptr<AnyCamera>> step() override
            {
                if (opening_ != nullptr)
                {
                    auto device = opening_->step();
                    if (not device)
                    {
                        return std::unexpected(device.error());
                    }
                    opening_.reset();
                    device_ = std::move(*device);
                    return make_unexpected(Errc::again);
                }
                assert(device_ != nullptr);
                if (not xml_)
                {
                    auto xml = device_->xml();
                    if (not xml)
                    {
                        return failed(xml.error());
                    }
                    xml_ = std::move(*xml);
                    return make_unexpected(Errc::again);
                }
                if constexpr (std::same_as<D, gev::Device>)
                {
                    if (auto taken = device_->take_control(false); not taken)
                    {
                        return failed(Error{taken.error().code, "take control"});
                    }
                }
                auto camera = BasicCamera<D>::parse(std::move(device_), *xml_);
                if (not camera)
                {
                    return std::unexpected(camera.error());
                }
                return std::make_unique<TypedCamera<D>>(std::move(*camera), options_);
            }

            steady_clock::time_point ready_at() const override
            {
                if (opening_ != nullptr)
                {
                    return opening_->ready_at();
                }
                if (device_ != nullptr)
                {
                    return std::max(device_->ready_at(), retry_at_);
                }
                return steady_clock::time_point::min();
            }

        private:
            result<std::unique_ptr<AnyCamera>> failed(Error error)
            {
                if (error == Errc::busy)
                {
                    retry_at_ = retry_at(*device_, steady_clock::now());
                    return make_unexpected(Errc::again);
                }
                return std::unexpected(std::move(error));
            }

            std::unique_ptr<Opening<D>> opening_;
            std::unique_ptr<D> device_;
            steady_clock::time_point retry_at_{steady_clock::time_point::min()};
            std::optional<std::string> xml_; // read, not yet parsed
            CameraOptions options_;
        };

        template<typename T>
        result<std::unique_ptr<Opening<AnyCamera>>> opening_of(result<std::unique_ptr<T>> opened, std::string_view spec,
                                                               CameraOptions const& options)
        {
            if (not opened)
            {
                return std::unexpected(Error{opened.error().code, std::string{spec}});
            }
            return camera_opening(std::move(*opened), options);
        }

    }

    template<typename D>
    std::unique_ptr<Opening<AnyCamera>> camera_opening(std::unique_ptr<Opening<D>> opening, CameraOptions const& options)
    {
        return std::make_unique<DeviceOpening<D>>(std::move(opening), nullptr, options);
    }

    template<typename D>
    std::unique_ptr<Opening<AnyCamera>> camera_opening(std::unique_ptr<D> device, CameraOptions const& options)
    {
        return std::make_unique<DeviceOpening<D>>(nullptr, std::move(device), options);
    }

    template std::unique_ptr<Opening<AnyCamera>> camera_opening(std::unique_ptr<gev::Device>, CameraOptions const&);
#if defined(__linux__)
    template std::unique_ptr<Opening<AnyCamera>> camera_opening(std::unique_ptr<u3v::Device>, CameraOptions const&);
    template std::unique_ptr<Opening<AnyCamera>> camera_opening(std::unique_ptr<uvc::Device>, CameraOptions const&);
    template std::unique_ptr<Opening<AnyCamera>> camera_opening(std::unique_ptr<Opening<realsense::Device>>, CameraOptions const&);
    template std::unique_ptr<Opening<AnyCamera>> camera_opening(std::unique_ptr<Opening<playerone::Device>>, CameraOptions const&);
    template std::unique_ptr<Opening<AnyCamera>> camera_opening(std::unique_ptr<Opening<touptek::Device>>, CameraOptions const&);
#endif

    result<std::unique_ptr<Opening<AnyCamera>>> AnyCamera::open(std::string_view spec, CameraOptions const& options)
    {
        std::size_t const colon = spec.find(':');
        if (colon == std::string_view::npos or colon + 1 == spec.size())
        {
            return make_unexpected(Errc::invalid_parameter, std::format("{}: expected <transport>:<camera>", spec));
        }
        std::string_view const transport = spec.substr(0, colon);
        std::string const wanted{spec.substr(colon + 1)};
        if (transport == "gev")
        {
            gev::Endpoint endpoint;
            if (::inet_pton(AF_INET, wanted.c_str(), endpoint.address.bytes.data()) != 1)
            {
                return make_unexpected(Errc::invalid_parameter, std::format("{}: {} is not an IPv4 address", spec, wanted));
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
        return make_unexpected(Errc::invalid_parameter,
                               std::format("{}: unknown transport {}, expected gev, u3v, uvc, realsense, playerone or touptek", spec, transport));
    }

    result<std::unique_ptr<Opening<AnyCamera>>> AnyCamera::open(VirtualDevice& device, CameraOptions const& options)
    {
        return camera_opening(std::make_unique<BorrowedDevice>(device), options);
    }

    Readiness readiness(AnyCamera const& camera)
    {
        return camera.current_readiness();
    }
}
