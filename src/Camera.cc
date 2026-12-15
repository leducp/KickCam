#include <algorithm>
#include <array>
#include <cassert>
#include <concepts>
#include <cstdint>
#include <format>
#include <string>
#include <utility>
#include <vector>

#include "fake/Device.h"
#include "kickcam/Control.h"
#include "kickcam/Discovery.h"
#include "kickcam/VirtualDevice.h"
#include "kickcam/gev/Network.h"
#if defined(__linux__)
#include "kickcam/playerone/Device.h"
#include "kickcam/playerone/Stream.h"
#include "kickcam/realsense/Device.h"
#include "kickcam/realsense/Stream.h"
#include "kickcam/touptek/Device.h"
#include "kickcam/touptek/Stream.h"
#include "kickcam/u3v/Device.h"
#include "kickcam/u3v/Stream.h"
#include "kickcam/uvc/Device.h"
#include "kickcam/uvc/Stream.h"
#endif

namespace kickcam
{
    namespace
    {
        result<uint16_t> packet_limit(gev::Device& device, CameraOptions const& options)
        {
            auto local = gev::interface_of(device.local_address());
            if (not local)
            {
                return std::unexpected(local.error());
            }
            uint32_t largest = UINT16_MAX;
            if (options.gev_stream.packet_size != 0)
            {
                largest = options.gev_stream.packet_size;
            }
            return static_cast<uint16_t>(std::min(local->mtu, largest));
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

        result<std::unique_ptr<Stream>> stream_of(fake::Device& device, CameraOptions const&)
        {
            return fake::Stream::open(device);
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
                stop();
                while (phase_ != Phase::stopped)
                {
                    if (auto stepped = advance(); not stepped and stepped.error() != Errc::again)
                    {
                        break;
                    }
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

            void start(std::span<std::span<uint8_t> const> buffers) override
            {
                assert(phase_ == Phase::stopped);
                buffers_.assign(buffers.begin(), buffers.end());
                phase_ = Phase::locking;
                failure_ = {};
                retry_at_ = steady_clock::time_point::min();
            }

            void stop() override
            {
                if (phase_ == Phase::started)
                {
                    phase_ = Phase::stopping;
                }
                else if (phase_ != Phase::stopped and phase_ < Phase::stopping)
                {
                    phase_ = Phase::closing;
                }
                else
                {
                    return;
                }
                failure_ = {};
                retry_at_ = steady_clock::time_point::min();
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
                if (phase_ != Phase::stopped and phase_ != Phase::started)
                {
                    return advance();
                }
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
                steady_clock::time_point stream_due = steady_clock::time_point::max();
                if (stream_ != nullptr)
                {
                    Readiness const streaming = readiness(*stream_);
                    ready.fds = streaming.fds;
                    stream_due = streaming.due;
                    ready.due = std::min(ready.due, stream_due);
                }
                // step() serves neither requests nor the heartbeat before the start ends.
                if (phase_ == Phase::negotiating)
                {
                    ready.due = std::min(stream_due, retry_at_);
                }
                else if (phase_ != Phase::stopped and phase_ != Phase::started)
                {
                    ready.due = retry_at_;
                }
                return ready;
            }

            // One phase of the start or stop under way: Errc::again until it ends, then its outcome.
            result<void> advance()
            {
                Phase const from = phase_;
                result<void> done{};
                switch (phase_)
                {
                    case Phase::locking:
                    {
                        // GigE needs unlocked parameters to negotiate. USB3 Vision needs them locked at stream open.
                        if constexpr (not GIGE)
                        {
                            done = lock_parameters(camera_.features(), true);
                        }
                        phase_ = Phase::opening;
                        break;
                    }
                    case Phase::opening:
                    {
                        if (buffers_.size() > MAX_QUEUED_BUFFERS)
                        {
                            done = make_unexpected(Errc::out_of_range, std::format("{} buffers, at most {}", buffers_.size(),
                                                                                   MAX_QUEUED_BUFFERS));
                            break;
                        }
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
                        for (std::span<uint8_t> buffer : buffers_)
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
                            done = lock_parameters(camera_.features(), true);
                        }
                        phase_ = Phase::acquiring;
                        break;
                    }
                    case Phase::acquiring:
                    {
                        done = execute(camera_.features(), "AcquisitionStart");
                        phase_ = Phase::started;
                        break;
                    }
                    case Phase::stopping:
                    {
                        if (not abandoned_)
                        {
                            done = execute(camera_.features(), "AcquisitionStop");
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
                            done = lock_parameters(camera_.features(), false);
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
                if (not done and from < Phase::started)
                {
                    phase_ = Phase::closing;
                }
                if (phase_ != Phase::stopped and phase_ != Phase::started)
                {
                    return make_unexpected(Errc::again);
                }
                if (failure_.code)
                {
                    return std::unexpected(std::exchange(failure_, {}));
                }
                return {};
            }

            // Phases before started are a start, which stop() cancels; phases after it are a stop.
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
            std::vector<std::span<uint8_t>> buffers_; // the caller's, queued when the stream opens
            std::unique_ptr<Stream> stream_; // after camera_: closed before its device
            Phase phase_{Phase::stopped};
            Error failure_;  // of the start or stop under way
            uint16_t packet_limit_{0};
            // When the phase is due: after a busy answer, or max while the stream's packet negotiation decides.
            steady_clock::time_point retry_at_{steady_clock::time_point::min()};
            bool abandoned_{false};
            bool destroying_{false};
        };

        // GigE Vision takes control once the XML parses, in a step of its own.
        template<typename D>
        class DeviceOpening final : public Opening<AnyCamera>
        {
        public:
            DeviceOpening(std::unique_ptr<Opening<D>> opening, CameraOptions const& options)
                : device_{std::move(opening)}
                , options_{options}
            {
            }

            DeviceOpening(std::unique_ptr<D> device, CameraOptions const& options)
                : parsing_{BasicCamera<D>::opening(std::move(device))}
                , options_{options}
            {
            }

            result<std::unique_ptr<AnyCamera>> step() override
            {
                if (device_ != nullptr)
                {
                    auto device = device_->step();
                    if (not device)
                    {
                        return std::unexpected(device.error());
                    }
                    device_.reset();
                    parsing_ = BasicCamera<D>::opening(std::move(*device));
                    return make_unexpected(Errc::again);
                }
                if (camera_ == nullptr)
                {
                    auto camera = parsing_->step();
                    if (not camera)
                    {
                        return std::unexpected(camera.error());
                    }
                    parsing_.reset();
                    camera_ = std::move(*camera);
                    if constexpr (GIGE)
                    {
                        return make_unexpected(Errc::again);
                    }
                }
                if constexpr (GIGE)
                {
                    if (auto taken = camera_->device().take_control(false); not taken)
                    {
                        if (taken.error() == Errc::busy)
                        {
                            retry_at_ = retry_at(camera_->device(), steady_clock::now());
                            return make_unexpected(Errc::again);
                        }
                        return std::unexpected(Error{taken.error().code, "take control"});
                    }
                }
                return std::make_unique<TypedCamera<D>>(std::move(*std::exchange(camera_, nullptr)), options_);
            }

            steady_clock::time_point ready_at() const override
            {
                if (device_ != nullptr)
                {
                    return device_->ready_at();
                }
                if (parsing_ != nullptr)
                {
                    return parsing_->ready_at();
                }
                if (camera_ != nullptr)
                {
                    return std::max(camera_->device().ready_at(), retry_at_);
                }
                return steady_clock::time_point::min();
            }

        private:
            static constexpr bool GIGE = std::same_as<D, gev::Device>;

            std::unique_ptr<Opening<D>> device_;
            std::unique_ptr<Opening<BasicCamera<D>>> parsing_;
            std::unique_ptr<BasicCamera<D>> camera_; // GigE: parsed, control not yet taken
            steady_clock::time_point retry_at_{steady_clock::time_point::min()};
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
            return AnyCamera::open(std::move(*opened), options);
        }
    }

    std::unique_ptr<Opening<AnyCamera>> AnyCamera::open(std::unique_ptr<gev::Device> device, CameraOptions const& options)
    {
        return std::make_unique<DeviceOpening<gev::Device>>(std::move(device), options);
    }

#if defined(__linux__)
    std::unique_ptr<Opening<AnyCamera>> AnyCamera::open(std::unique_ptr<u3v::Device> device, CameraOptions const& options)
    {
        return std::make_unique<DeviceOpening<u3v::Device>>(std::move(device), options);
    }

    std::unique_ptr<Opening<AnyCamera>> AnyCamera::open(std::unique_ptr<uvc::Device> device, CameraOptions const& options)
    {
        return std::make_unique<DeviceOpening<uvc::Device>>(std::move(device), options);
    }

    std::unique_ptr<Opening<AnyCamera>> AnyCamera::open(std::unique_ptr<Opening<realsense::Device>> device, CameraOptions const& options)
    {
        return std::make_unique<DeviceOpening<realsense::Device>>(std::move(device), options);
    }

    std::unique_ptr<Opening<AnyCamera>> AnyCamera::open(std::unique_ptr<Opening<playerone::Device>> device, CameraOptions const& options)
    {
        return std::make_unique<DeviceOpening<playerone::Device>>(std::move(device), options);
    }

    std::unique_ptr<Opening<AnyCamera>> AnyCamera::open(std::unique_ptr<Opening<touptek::Device>> device, CameraOptions const& options)
    {
        return std::make_unique<DeviceOpening<touptek::Device>>(std::move(device), options);
    }
#endif

    result<std::unique_ptr<Opening<AnyCamera>>> AnyCamera::open(std::string_view spec, CameraOptions const& options)
    {
        if (spec.starts_with("fake:"))
        {
            auto device = fake::Device::open(spec.substr(5));
            if (not device)
            {
                return std::unexpected(std::move(device.error()));
            }
            return std::make_unique<DeviceOpening<fake::Device>>(std::move(*device), options);
        }
        std::size_t const colon = spec.find(':');
        if (colon == std::string_view::npos or colon + 1 == spec.size())
        {
            return make_unexpected(Errc::invalid_parameter, std::format("{}: expected <transport>:<camera>", spec));
        }
        std::string_view const transport = spec.substr(0, colon);
#if defined(__linux__)
        std::array<std::string_view, 6> const transports{"gev", "uvc", "realsense", "u3v", "playerone", "touptek"};
#else
        std::array<std::string_view, 1> const transports{"gev"};
#endif
        if (not std::ranges::contains(transports, transport))
        {
            return make_unexpected(Errc::invalid_parameter,
                                   std::format("{}: unknown transport {}, expected gev, u3v, uvc, realsense, playerone, touptek or fake", spec,
                                               transport));
        }
        std::string id{spec.substr(colon + 1)};
        bool direct = id.starts_with('/');
        if (transport == "gev")
        {
            auto endpoint = gev::to_endpoint(id);
            direct = endpoint or endpoint.error() != Errc::invalid_parameter;
        }
        if (not direct)
        {
            auto found = find(spec, options.gev_discovery);
            if (not found)
            {
                return std::unexpected(found.error());
            }
            id = found->spec.substr(colon + 1);
        }

#if defined(__linux__)
        if (transport == "uvc")
        {
            return opening_of(uvc::Device::open(id), spec, options);
        }
        if (transport == "realsense")
        {
            return opening_of(realsense::Device::open(id), spec, options);
        }
        if (transport == "u3v")
        {
            return opening_of(u3v::Device::open(id), spec, options);
        }
        if (transport == "playerone")
        {
            return opening_of(playerone::Device::open(id), spec, options);
        }
        if (transport == "touptek")
        {
            return opening_of(touptek::Device::open(id), spec, options);
        }
#endif
        auto const open = [&options](gev::Endpoint endpoint) { return gev::Device::open(endpoint, options.gev_control); };
        return opening_of(gev::to_endpoint(id).and_then(open), spec, options);
    }

    result<std::unique_ptr<Opening<AnyCamera>>> AnyCamera::open(VirtualDevice& device, CameraOptions const& options)
    {
        return std::make_unique<DeviceOpening<BorrowedDevice>>(std::make_unique<BorrowedDevice>(device), options);
    }

    Readiness readiness(AnyCamera const& camera)
    {
        return camera.current_readiness();
    }
}
