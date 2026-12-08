#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>

#include <algorithm>
#include <cassert>
#include <cstring>
#include <format>
#include <fstream>
#include <optional>
#include <string_view>
#include <utility>

#include "kickcam/genapi/NodeMap.h"
#include "kickcam/gev/Network.h"
#include "kickcam/gev/Serving.h"
#include "kickcam/version.h"
#include "gev/Gvsp.h"
#include "gev/ServingChecks.h"

namespace kickcam::gev
{
    namespace
    {
        constexpr std::size_t MAX_IDENTITY = 16;
        constexpr std::size_t MAX_BUFFERS = 32;

        struct Local
        {
            uint32_t index;
            Ipv4 netmask;
            uint32_t mtu;
            std::string name;
        };

        // Link speed in Mbit/s, or zero if unknown.
        int64_t link_speed(std::string const& interface)
        {
            std::ifstream file{std::format("/sys/class/net/{}/speed", interface)};
            int64_t speed = 0;
            if (not (file >> speed) or speed < 0)
            {
                return 0;
            }
            return speed;
        }

        result<Local, std::string> local_interface(Ipv4 address)
        {
            ifaddrs* list = nullptr;
            if (::getifaddrs(&list) < 0)
            {
                return std::unexpected(std::string{"getifaddrs failed"});
            }
            std::string found;
            result<Local, std::string> local = std::unexpected(std::string{});
            for (ifaddrs* entry = list; entry != nullptr; entry = entry->ifa_next)
            {
                if (entry->ifa_addr == nullptr or entry->ifa_addr->sa_family != AF_INET or entry->ifa_netmask == nullptr
                    or (entry->ifa_flags & IFF_UP) == 0)
                {
                    continue;
                }
                Ipv4 assigned;
                Ipv4 netmask;
                std::memcpy(assigned.bytes.data(), &reinterpret_cast<sockaddr_in const*>(entry->ifa_addr)->sin_addr, 4);
                std::memcpy(netmask.bytes.data(), &reinterpret_cast<sockaddr_in const*>(entry->ifa_netmask)->sin_addr, 4);
                found += std::format(" {} ({})", to_string(assigned), entry->ifa_name);
                if (assigned == address and not local)
                {
                    std::string const name{entry->ifa_name, std::strcspn(entry->ifa_name, ":")};
                    local = Local{::if_nametoindex(name.c_str()), netmask, 0, name};
                }
            }
            ::freeifaddrs(list);
            if (not local)
            {
                return std::unexpected(std::format("{} is not on an up interface; up IPv4 addresses:{}", to_string(address), found));
            }
            auto mtu = interface_mtu(local->index);
            if (not mtu)
            {
                return std::unexpected(std::format("MTU of {}: {}", to_string(address), mtu.error().message()));
            }
            if (*mtu < gvsp::MIN_PACKET_SIZE)
            {
                return std::unexpected(std::format("{}: MTU {} below {}", to_string(address), *mtu, gvsp::MIN_PACKET_SIZE));
            }
            local->mtu = *mtu;
            return *local;
        }

        std::string text_of(genapi::NodeMap& features, std::string_view name, std::string_view fallback)
        {
            auto* node = features.get<genapi::String>(name);
            if (node == nullptr)
            {
                return std::string{fallback};
            }
            auto value = node->get();
            if (not value or value->empty())
            {
                return std::string{fallback};
            }
            return *value;
        }

        bool printable(std::string_view text)
        {
            return std::ranges::all_of(text, [](char c) { return c >= 0x20 and c < 0x7F; });
        }

        result<void> validate(std::vector<ServedSource>& sources, ServingOptions const& options)
        {
            if (sources.size() > SERVING_MAX)
            {
                return std::unexpected(Error{make_error_code(Errc::out_of_range), std::format("at most {} sources", SERVING_MAX)});
            }
            if (options.buffers < 1 or options.buffers + options.resend_frames + 1 > MAX_BUFFERS)
            {
                return std::unexpected(Error{make_error_code(Errc::out_of_range),
                                             std::format("buffers must be at least 1 and buffers + resend_frames at most {}", MAX_BUFFERS - 1)});
            }
            if (options.max_packet_size < gvsp::MIN_PACKET_SIZE)
            {
                return std::unexpected(Error{make_error_code(Errc::out_of_range),
                                             std::format("max_packet_size below {}", gvsp::MIN_PACKET_SIZE)});
            }
            if (options.period <= 0ns)
            {
                return std::unexpected(Error{make_error_code(Errc::out_of_range), "period must be positive"});
            }
            auto invalid = [](std::string detail) { return std::unexpected(Error{make_error_code(Errc::invalid_parameter), std::move(detail)}); };
            for (std::size_t i = 0; i < sources.size(); ++i)
            {
                ServedSource& source = sources[i];
                if (source.spec.empty())
                {
                    return invalid("a source without spec");
                }
                if (source.address == Ipv4{})
                {
                    return invalid(std::format("{}: no address", source.spec));
                }
                if (source.name.empty())
                {
                    return invalid(std::format("{}: no name", source.spec));
                }
                if (source.serial.empty())
                {
                    source.serial = source.name;
                }
                for (std::string const& text : {source.name, source.serial})
                {
                    if (text.size() > MAX_IDENTITY or not printable(text))
                    {
                        return invalid(std::format("{}: at most {} printable ASCII bytes", text, MAX_IDENTITY));
                    }
                }
                for (std::size_t k = 0; k < i; ++k)
                {
                    ServedSource const& other = sources[k];
                    if (other.address == source.address and other.port == source.port and source.port != 0)
                    {
                        return invalid(std::format("{} and {} share the address {}", other.spec, source.spec, to_string(source.address)));
                    }
                    if (other.name == source.name or other.serial == source.serial)
                    {
                        return invalid(std::format("{} and {} share a name or serial", other.spec, source.spec));
                    }
                }
            }
            return {};
        }
    }

    struct Serving::Source
    {
        ServedSource config;
        std::optional<Node> node; // as opened, while open: to refuse a node served twice and to detect a replug
        std::vector<std::vector<uint8_t>> kept;  // a bridge pool its source stream may still write: outlives the camera
        std::optional<Acquisition> retired;      // a failed camera, until the next step: the caller's requests go first
        std::optional<Acquisition> acquisition;
        std::unique_ptr<Bridge> bridge; // after acquisition: destroyed first
        Local local{};
        Pacing pacing{};
        steady_clock::time_point due{steady_clock::time_point::min()};
        bool closed{false};
    };

    Serving::Serving(std::vector<ServedSource> sources, ServingOptions options)
        : options_{std::move(options)}
        , check_at_{steady_clock::now() + options_.period}
    {
        for (ServedSource& source : sources)
        {
            sources_.push_back(std::make_unique<Source>(std::move(source)));
        }
    }

    Serving::Serving(Serving&&) = default;
    Serving& Serving::operator=(Serving&&) = default;
    Serving::~Serving() = default;

    result<Serving> Serving::open(std::vector<ServedSource> sources, ServingOptions options)
    {
        auto valid = validate(sources, options);
        if (not valid)
        {
            return std::unexpected(valid.error());
        }
        return Serving{std::move(sources), std::move(options)};
    }

    std::span<ServingEvent const> Serving::events() const
    {
        return events_;
    }

    AnyCamera* Serving::camera(std::size_t source)
    {
        assert(source < sources_.size());
        Source& found = *sources_[source];
        if (not found.acquisition)
        {
            return nullptr;
        }
        return found.acquisition->camera();
    }

    Bridge* Serving::bridge(std::size_t source)
    {
        assert(source < sources_.size());
        return sources_[source]->bridge.get();
    }

    void Serving::close(std::size_t source)
    {
        assert(source < sources_.size());
        Source& found = *sources_[source];
        found.bridge.reset();
        found.acquisition.reset();
        found.retired.reset();
        found.kept.clear();
        found.node.reset();
        found.closed = true;
    }

    Readiness Serving::readiness_of(Source& source) const
    {
        if (source.bridge != nullptr)
        {
            Readiness served = readiness(*source.bridge);
            served.due = std::min(served.due, readiness(*source.acquisition->camera()).due);
            return served;
        }
        if (source.acquisition)
        {
            return readiness(*source.acquisition);
        }
        if (source.closed)
        {
            return {};
        }
        return {{}, source.due};
    }

    Readiness readiness(Serving const& serving)
    {
        steady_clock::time_point due = serving.check_at_;
        std::size_t count = 0;
        for (auto const& source : serving.sources_)
        {
            Readiness const ready = serving.readiness_of(*source);
            due = std::min(due, ready.due);
            for (pollfd const& fd : ready.fds)
            {
                assert(count < serving.descriptors_.size());
                serving.descriptors_[count] = fd;
                ++count;
            }
        }
        return {std::span{serving.descriptors_}.first(count), due};
    }

    result<void> Serving::step()
    {
        events_.clear();
        for (auto const& source : sources_)
        {
            source->retired.reset();
            source->kept.clear();
        }
        std::array<Readiness, SERVING_MAX> set{};
        std::array<bool, SERVING_MAX> ready{};
        std::size_t const count = sources_.size();
        for (std::size_t i = 0; i < count; ++i)
        {
            set[i] = readiness_of(*sources_[i]);
        }
        auto polled = wait_any(std::span{set}.first(count), std::span{ready}.first(count), steady_clock::time_point::min());
        if (not polled)
        {
            return polled;
        }
        for (std::size_t i = 0; i < count; ++i)
        {
            if (ready[i])
            {
                advance(i, steady_clock::now());
            }
        }
        auto const now = steady_clock::now();
        if (check_at_ <= now)
        {
            check(now);
        }
        return {};
    }

    void Serving::advance(std::size_t index, steady_clock::time_point now)
    {
        Source& source = *sources_[index];
        if (source.bridge != nullptr)
        {
            AnyCamera& camera = *source.acquisition->camera();
            auto stepped = camera.step(now);
            if (stepped)
            {
                stepped = source.bridge->step();
            }
            if (not stepped)
            {
                if (stepped.error() == Errc::device_lost or stepped.error() == Errc::timeout)
                {
                    camera.abandon();
                }
                fail(index, ServingEvent::Kind::stopped, stepped.error().message(), now);
            }
            return;
        }
        if (not source.acquisition)
        {
            start(index, now);
            return;
        }

        Acquisition& acquisition = *source.acquisition;
        Acquisition::State const before = acquisition.state();
        if (before == Acquisition::State::configured)
        {
            serve(source, index, now);
            return;
        }
        auto stepped = acquisition.step(now);
        if (not stepped and stepped.error() != Errc::again)
        {
            Error const& error = stepped.error();
            if (before == Acquisition::State::opening)
            {
                ServingEvent::Kind kind = ServingEvent::Kind::retrying;
                if (error == Errc::not_available or error == Errc::invalid_parameter)
                {
                    kind = ServingEvent::Kind::refused;
                }
                fail(index, kind, std::format("open {}: {}", source.config.spec, error.message()), now);
                return;
            }
            ServingEvent::Kind kind = ServingEvent::Kind::retrying;
            if (not transient(error.code))
            {
                kind = ServingEvent::Kind::refused;
            }
            fail(index, kind, error.message(), now);
            return;
        }
        Acquisition::State const after = acquisition.state();
        if (before == Acquisition::State::opening and after != before)
        {
            report(index, ServingEvent::Kind::progress, "opened");
        }
        if (after == Acquisition::State::configured)
        {
            if (not source.config.settings.empty())
            {
                report(index, ServingEvent::Kind::progress, std::format("{} settings written", source.config.settings.size()));
            }
            serve(source, index, now);
        }
    }

    void Serving::start(std::size_t index, steady_clock::time_point now)
    {
        Source& source = *sources_[index];
        // An adapter can come back under a new index.
        auto local = local_interface(source.config.address);
        if (not local)
        {
            fail(index, ServingEvent::Kind::retrying, local.error(), now);
            return;
        }
        source.local = *local;

        std::string_view const path = node_path(source.config.spec);
        if (not path.empty())
        {
            auto node = node_at(std::string{path});
            if (not node)
            {
                fail(index, ServingEvent::Kind::retrying, node.error(), now);
                return;
            }
            for (auto const& other : sources_)
            {
                if (other->node and other->node->number == node->number)
                {
                    fail(index, ServingEvent::Kind::refused, std::format("{} is already served", path), now);
                    return;
                }
            }
            source.node = *node;
        }

        report(index, ServingEvent::Kind::progress, std::format("opening {}", source.config.spec));
        AcquisitionOptions const options{options_.buffers, options_.camera};
        auto opened = [&]
        {
            if (source.config.open)
            {
                return Acquisition::open(source.config.open(), source.config.settings, options);
            }
            return Acquisition::open(source.config.spec, source.config.settings, options);
        }();
        if (not opened)
        {
            ServingEvent::Kind kind = ServingEvent::Kind::retrying;
            if (opened.error() == Errc::not_available or opened.error() == Errc::invalid_parameter)
            {
                kind = ServingEvent::Kind::refused;
            }
            fail(index, kind, std::format("open {}: {}", source.config.spec, opened.error().message()), now);
            return;
        }
        source.acquisition.emplace(std::move(*opened));
    }

    void Serving::serve(Source& source, std::size_t index, steady_clock::time_point now)
    {
        AnyCamera& camera = *source.acquisition->camera();
        genapi::NodeMap& features = camera.features();
        Local const& local = source.local;

        BridgeOptions options;
        options.queued = options_.buffers;
        options.server.resend_history = options_.resend_frames;
        options.server.max_packet_size = static_cast<uint16_t>(std::min<uint32_t>(local.mtu, options_.max_packet_size));
        DeviceInfo& info = options.server.identity.info;
        info.vendor = text_of(features, "DeviceVendorName", "KickCam");
        info.model = text_of(features, "DeviceModelName", "bridge");
        info.version = text_of(features, "DeviceVersion", KICKCAM_GIT_DESCRIBE);
        info.serial = source.config.serial;
        info.user_name = source.config.name;
        options.server.identity.control = {source.config.address, source.config.port, local.index};
        options.server.identity.netmask = local.netmask;
        options.server.priority = options_.priority;
        options.server.dscp = options_.dscp;
        int64_t rate = options_.pace_rate;
        if (rate < 0)
        {
            rate = link_speed(local.name) * 1'000'000 / 8 / 2;
        }
        options.server.pace_rate = static_cast<uint64_t>(rate);

        BridgeSource const bridged{camera.device(), features, [&camera] { return camera.open_stream(); },
                                   [&source](std::vector<std::vector<uint8_t>> pool) { source.kept = std::move(pool); }};
        auto bridge = Bridge::open(bridged, options);
        if (not bridge)
        {
            if (bridge.error() == Errc::again)
            {
                return;
            }
            fail(index, ServingEvent::Kind::retrying, std::format("bridge: {}", bridge.error().message()), now);
            return;
        }
        source.bridge = std::move(*bridge);
        source.pacing = {};

        std::string pacing = "packets in bursts";
        if (rate > 0)
        {
            pacing = std::format("packets paced at {} Mbit/s", rate * 8 / 1'000'000);
        }
        else if (options_.pace_rate < 0)
        {
            pacing = std::format("packets in bursts ({} reports no link speed)", local.name);
        }
        std::string name = info.model;
        if (not info.vendor.empty() and info.vendor != info.model)
        {
            name = std::format("{} {}", info.vendor, info.model);
        }
        report(index, ServingEvent::Kind::serving,
               std::format("{} serial {} at {}, packets up to {} bytes, {}", name, info.serial,
                           to_string(source.bridge->server().endpoint().address), options.server.max_packet_size, pacing));
    }

    void Serving::check(steady_clock::time_point now)
    {
        for (std::size_t i = 0; i < sources_.size(); ++i)
        {
            Source& source = *sources_[i];
            if (source.bridge == nullptr)
            {
                continue;
            }
            Bridge::Counters const counters = source.bridge->counters();
            if (pace_too_low(source.pacing, counters.frames, counters.overruns))
            {
                report(i, ServingEvent::Kind::pacing, "frames arrive before the previous one is paced out");
            }
            // A stopped stream has no descriptor to report an unplug.
            std::string_view const path = node_path(source.config.spec);
            if (source.node and node_at(std::string{path}) != *source.node)
            {
                source.acquisition->camera()->abandon();
                fail(i, ServingEvent::Kind::stopped, std::format("{} is gone", path), now);
            }
        }
        check_at_ += ((now - check_at_) / options_.period + 1) * options_.period;
    }

    void Serving::fail(std::size_t index, ServingEvent::Kind kind, std::string detail, steady_clock::time_point now)
    {
        Source& source = *sources_[index];
        source.bridge.reset();
        if (source.acquisition)
        {
            source.retired.emplace(std::move(*source.acquisition));
            source.acquisition.reset();
        }
        source.node.reset();
        source.due = now + options_.period;
        report(index, kind, std::move(detail));
    }

    void Serving::report(std::size_t index, ServingEvent::Kind kind, std::string detail)
    {
        events_.push_back({index, kind, std::move(detail), steady_clock::now()});
    }
}
