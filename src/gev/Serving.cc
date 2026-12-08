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

#include "kickcam/Requests.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/gev/Network.h"
#include "kickcam/gev/Serving.h"
#include "kickcam/version.h"
#include "genapi/Number.h"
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

        // Link speed in Mbit/s, or 0 when unknown.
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

        std::string message(Error const& error)
        {
            if (error.detail.empty())
            {
                return error.code.message();
            }
            return std::format("{} ({})", error.code.message(), error.detail);
        }

        steady_clock::time_point retry_at(steady_clock::time_point ready, steady_clock::time_point now)
        {
            if (ready <= now)
            {
                return now + 10ms;
            }
            return ready;
        }

        // A request writing the setting, as genapi::set_from_text reads its text.
        result<std::unique_ptr<Request>, Error> submit(genapi::NodeMap& features, Requests& queue, Setting const& setting)
        {
            auto const never = steady_clock::time_point::max();
            std::string_view const text = setting.value;
            auto invalid = [&](std::string_view kind)
            {
                return std::unexpected(Error{make_error_code(Errc::invalid_value), std::format("{}: {} is not {}", setting.feature, text, kind)});
            };
            if (auto* integer = features.get<genapi::Integer>(setting.feature))
            {
                auto value = genapi::to_int(text);
                if (not value)
                {
                    return invalid("an integer");
                }
                auto request = std::make_unique<Request>(queue, *integer);
                request->set<int64_t>(*value, never);
                return request;
            }
            if (auto* real = features.get<genapi::Float>(setting.feature))
            {
                auto value = genapi::to_double(text);
                if (not value)
                {
                    return invalid("a number");
                }
                auto request = std::make_unique<Request>(queue, *real);
                request->set<double>(*value, never);
                return request;
            }
            if (auto* boolean = features.get<genapi::Boolean>(setting.feature))
            {
                bool const value = text == "1" or text == "true" or text == "True";
                if (not value and text != "0" and text != "false" and text != "False")
                {
                    return invalid("a boolean");
                }
                auto request = std::make_unique<Request>(queue, *boolean);
                request->set<bool>(value, never);
                return request;
            }
            if (auto* enumeration = features.get<genapi::Enumeration>(setting.feature))
            {
                auto entries = enumeration->entries();
                auto entry = std::ranges::find(entries, text, [](genapi::EnumEntry const* found) { return found->name(); });
                if (entry == entries.end())
                {
                    return invalid("an entry");
                }
                auto request = std::make_unique<Request>(queue, *enumeration);
                request->set<int64_t>((*entry)->value(), never);
                return request;
            }
            if (auto* command = features.get<genapi::Command>(setting.feature))
            {
                auto request = std::make_unique<Request>(queue, *command);
                request->execute(never);
                return request;
            }
            return std::unexpected(Error{make_error_code(Errc::not_available),
                                         std::format("{}: no integer, float, boolean, enumeration or command feature", setting.feature)});
        }

        result<void, Error> validate(std::vector<ServedSource>& sources, ServingOptions const& options)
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
        std::unique_ptr<Opening<AnyCamera, Error>> opening;
        std::unique_ptr<AnyCamera> camera;
        std::unique_ptr<Request> request; // the setting under way; destroyed before its queue in camera
        std::unique_ptr<Bridge> bridge;   // after camera: destroyed first
        std::size_t written{0};         // settings
        Local local{};
        Pacing pacing{};
        steady_clock::time_point due{steady_clock::time_point::min()};
        bool abandoned{false};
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

    result<Serving, Error> Serving::open(std::vector<ServedSource> sources, ServingOptions options)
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
        return sources_.at(source)->camera.get();
    }

    Bridge* Serving::bridge(std::size_t source)
    {
        return sources_.at(source)->bridge.get();
    }

    Readiness Serving::readiness_of(Source const& source) const
    {
        if (source.bridge != nullptr)
        {
            Readiness served = readiness(*source.bridge);
            served.due = std::min(served.due, readiness(*source.camera).due);
            return served;
        }
        if (source.camera != nullptr)
        {
            return {{}, std::min(source.due, readiness(*source.camera).due)};
        }
        if (source.abandoned)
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
        if (source.camera != nullptr)
        {
            auto stepped = source.camera->step(now);
            if (not stepped)
            {
                if (stepped.error() == Errc::device_lost or stepped.error() == Errc::timeout)
                {
                    source.camera->abandon();
                }
                ServingEvent::Kind kind = ServingEvent::Kind::retrying;
                if (source.bridge != nullptr)
                {
                    kind = ServingEvent::Kind::stopped;
                }
                fail(index, kind, stepped.error().message(), false, now);
                return;
            }
        }
        if (source.bridge != nullptr)
        {
            auto stepped = source.bridge->step();
            if (not stepped)
            {
                if (stepped.error() == Errc::device_lost or stepped.error() == Errc::timeout)
                {
                    source.camera->abandon();
                }
                fail(index, ServingEvent::Kind::stopped, stepped.error().message(), false, now);
            }
            return;
        }
        if (source.camera != nullptr)
        {
            configure(source, index, now);
            return;
        }
        if (source.opening == nullptr)
        {
            start(index, now);
            return;
        }

        auto camera = source.opening->step();
        if (not camera)
        {
            if (camera.error().code == Errc::again)
            {
                source.due = steady_clock::time_point::min();
                return;
            }
            if (camera.error().code == Errc::busy)
            {
                source.due = retry_at(source.opening->ready_at(), now);
                report(index, ServingEvent::Kind::progress, "open step: busy");
                return;
            }
            bool const configuration = camera.error().code == Errc::not_available or camera.error().code == Errc::invalid_parameter;
            fail(index, ServingEvent::Kind::retrying, std::format("open {}: {}", source.config.spec, message(camera.error())), configuration, now);
            return;
        }
        source.opening.reset();
        source.camera = std::move(*camera);
        source.written = 0;
        source.due = steady_clock::time_point::min();
        report(index, ServingEvent::Kind::progress, "opened");
    }

    void Serving::start(std::size_t index, steady_clock::time_point now)
    {
        Source& source = *sources_[index];
        // An adapter can come back under a new index.
        auto local = local_interface(source.config.address);
        if (not local)
        {
            fail(index, ServingEvent::Kind::retrying, local.error(), false, now);
            return;
        }
        source.local = *local;

        std::string_view const path = node_path(source.config.spec);
        if (not path.empty())
        {
            // Only this node: discovery would scan every camera each period one is missing.
            auto node = node_at(std::string{path});
            if (not node)
            {
                fail(index, ServingEvent::Kind::retrying, node.error(), false, now);
                return;
            }
            for (auto const& other : sources_)
            {
                if (other->node and other->node->number == node->number)
                {
                    fail(index, ServingEvent::Kind::retrying, std::format("{} is already served", path), true, now);
                    return;
                }
            }
            source.node = *node;
        }

        report(index, ServingEvent::Kind::progress, std::format("opening {}", source.config.spec));
        auto opened = [&]() -> result<std::unique_ptr<Opening<AnyCamera, Error>>, Error>
        {
            if (source.config.open)
            {
                return source.config.open();
            }
            return AnyCamera::open(source.config.spec, options_.camera);
        }();
        if (not opened)
        {
            bool const configuration = opened.error().code == Errc::not_available or opened.error().code == Errc::invalid_parameter;
            fail(index, ServingEvent::Kind::retrying, std::format("open {}: {}", source.config.spec, message(opened.error())), configuration, now);
            return;
        }
        source.opening = std::move(*opened);
        source.due = steady_clock::time_point::min();
    }

    void Serving::configure(Source& source, std::size_t index, steady_clock::time_point now)
    {
        if (source.request != nullptr)
        {
            Setting const& setting = source.config.settings[source.written];
            RequestStatus const status = source.request->status();
            if (status == RequestStatus::queued)
            {
                return;
            }
            std::error_code const error = source.request->error();
            source.request.reset();
            if (status != RequestStatus::done)
            {
                std::string detail = std::format("{}={}: {}", setting.feature, setting.value, error.message());
                fail(index, ServingEvent::Kind::retrying, std::move(detail), error and not transient(error), now);
                return;
            }
            ++source.written;
            source.due = steady_clock::time_point::min();
            report(index, ServingEvent::Kind::progress, std::format("{}={}", setting.feature, setting.value));
            return;
        }
        if (source.written == source.config.settings.size())
        {
            serve(source, index, now);
            return;
        }
        auto submitted = submit(source.camera->features(), source.camera->requests(), source.config.settings[source.written]);
        if (not submitted)
        {
            fail(index, ServingEvent::Kind::retrying, submitted.error().detail, true, now);
            return;
        }
        source.request = std::move(*submitted);
        source.due = steady_clock::time_point::max(); // the camera's requests say when
    }

    void Serving::serve(Source& source, std::size_t index, steady_clock::time_point now)
    {
        AnyCamera& camera = *source.camera;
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

        BridgeSource const bridged{camera.device(), features, [&camera] { return camera.open_stream(); }};
        auto bridge = Bridge::open(bridged, options);
        if (not bridge)
        {
            fail(index, ServingEvent::Kind::retrying, std::format("bridge: {}", message(bridge.error())), false, now);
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
                source.camera->abandon();
                fail(i, ServingEvent::Kind::stopped, std::format("{} is gone", path), false, now);
            }
        }
        while (check_at_ <= now)
        {
            check_at_ += options_.period;
        }
    }

    void Serving::fail(std::size_t index, ServingEvent::Kind kind, std::string detail, bool configuration, steady_clock::time_point now)
    {
        Source& source = *sources_[index];
        source.bridge.reset();
        source.request.reset();
        source.camera.reset();
        source.opening.reset();
        source.node.reset();
        source.due = now + options_.period;
        if (configuration)
        {
            source.abandoned = true;
            kind = ServingEvent::Kind::abandoned;
        }
        report(index, kind, std::move(detail));
    }

    void Serving::report(std::size_t index, ServingEvent::Kind kind, std::string detail)
    {
        events_.push_back({index, kind, std::move(detail), steady_clock::now()});
    }
}
