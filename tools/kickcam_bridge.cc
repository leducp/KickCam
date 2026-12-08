#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/sysmacros.h>

#include <algorithm>
#include <array>
#include <csignal>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kickcam/Device.h"
#include "kickcam/Error.h"
#include "kickcam/Opening.h"
#include "kickcam/Stream.h"
#include "kickcam/Readiness.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/gev/Bridge.h"
#include "kickcam/gev/Network.h"
#include "kickcam/playerone/Device.h"
#include "kickcam/playerone/Stream.h"
#include "kickcam/realsense/Device.h"
#include "kickcam/realsense/Stream.h"
#include "kickcam/uvc/Device.h"
#include "kickcam/uvc/Stream.h"
#include "kickcam/version.h"

#include "Serving.h"
#include "find_device.h"

using namespace kickcam;
using namespace kickcam::bridge;
namespace fs = std::filesystem;

namespace
{
    // GVCP sockets and the source stream: wait_any takes at most WAIT_ANY_FDS descriptors in all.
    constexpr std::size_t BRIDGE_DESCRIPTORS = 3;
    static_assert(MAX_CAMERAS * BRIDGE_DESCRIPTORS <= WAIT_ANY_FDS);

    volatile std::sig_atomic_t stopping = 0;

    void stop(int)
    {
        stopping = 1;
    }

    void usage()
    {
        std::println(stderr, "usage: kickcam_bridge [--max-packet-size N] [--buffers N] [--resend-frames K] [--priority P] [--dscp D]\n"
                             "                      [--pace-rate MBITS] [--stats]\n"
                             "                      --camera PATH --address IP --name NAME [--serial S] [--set FEATURE=VALUE]...\n"
                             "                     [--camera PATH --address IP --name NAME [--serial S] [--set FEATURE=VALUE]...]...\n"
                             "Serves each camera (UVC, RealSense or Player One: a video node, udev link or USB node) as a GigE Vision\n"
                             "device on its own local IPv4 address. Options after --camera apply to it.");
    }

    struct Local
    {
        uint32_t index;
        gev::Ipv4 netmask;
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

    result<Local, std::string> local_interface(gev::Ipv4 address)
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
            gev::Ipv4 assigned;
            gev::Ipv4 netmask;
            std::memcpy(assigned.bytes.data(), &reinterpret_cast<sockaddr_in const*>(entry->ifa_addr)->sin_addr, 4);
            std::memcpy(netmask.bytes.data(), &reinterpret_cast<sockaddr_in const*>(entry->ifa_netmask)->sin_addr, 4);
            found += std::format(" {} ({})", gev::to_string(assigned), entry->ifa_name);
            if (assigned == address and not local)
            {
                std::string const name{entry->ifa_name, std::strcspn(entry->ifa_name, ":")};
                local = Local{::if_nametoindex(name.c_str()), netmask, 0, name};
            }
        }
        ::freeifaddrs(list);
        if (not local)
        {
            return std::unexpected(std::format("{} is not on an up interface; up IPv4 addresses:{}", gev::to_string(address), found));
        }
        auto mtu = gev::interface_mtu(local->index);
        if (not mtu)
        {
            return std::unexpected(std::format("MTU of {}: {}", gev::to_string(address), mtu.error().message()));
        }
        if (*mtu < MIN_PACKET_SIZE)
        {
            return std::unexpected(std::format("{}: MTU {} below {}", gev::to_string(address), *mtu, MIN_PACKET_SIZE));
        }
        local->mtu = *mtu;
        return *local;
    }

    struct Failure
    {
        std::string message;
        bool configuration; // exits at startup; no longer retried once serving
        bool busy{false};   // the open is still running
    };

    struct Source
    {
        Node node; // as opened, to refuse a camera served twice and to detect a replug
        std::unique_ptr<kickcam::Device> device;
        std::unique_ptr<genapi::NodeMap> features; // refers to device
        std::function<result<std::unique_ptr<kickcam::Stream>>()> open_stream;
    };

    Failure open_failure(std::error_code error, std::string const& id)
    {
        if (error == Errc::not_available)
        {
            return Failure{std::format("{}: not a UVC, RealSense or Player One camera", id), true};
        }
        return Failure{std::format("open {}: {}", id, error.message()), false};
    }

    template<typename S, typename D>
    result<Source, Failure> source_of(result<std::unique_ptr<D>> device, std::string const& id, Node node)
    {
        if (not device)
        {
            return std::unexpected(open_failure(device.error(), id));
        }
        auto xml = (*device)->xml();
        if (not xml)
        {
            return std::unexpected(Failure{std::format("XML of {}: {}", id, xml.error().message()), false});
        }
        auto features = genapi::NodeMap::parse(*xml, **device);
        if (not features)
        {
            return std::unexpected(Failure{std::format("XML of {}: {}", id, features.error()), false});
        }
        D& typed = **device;
        auto open_stream = [&typed]() -> result<std::unique_ptr<kickcam::Stream>>
        {
            auto stream = S::open(typed);
            if (not stream)
            {
                return std::unexpected(stream.error());
            }
            return std::unique_ptr<kickcam::Stream>{std::move(*stream)};
        };
        return Source{node, std::move(*device), std::make_unique<genapi::NodeMap>(std::move(*features)), open_stream};
    }

    // An open stepped from the main loop until it yields the source.
    struct Pending
    {
        Local local;
        Node node;
        std::function<result<Source, Failure>()> step; // Failure::busy until the open finishes
        std::function<steady_clock::time_point()> ready_at;
        steady_clock::time_point due{steady_clock::time_point::min()};
    };

    template<typename S, typename D>
    result<Pending, Failure> pending_of(result<std::unique_ptr<Opening<D>>> opened, std::string const& id, Local const& local, Node node)
    {
        if (not opened)
        {
            return std::unexpected(open_failure(opened.error(), id));
        }
        std::shared_ptr<Opening<D>> opening = std::move(*opened);
        auto step = [opening, id, node]() -> result<Source, Failure>
        {
            auto device = opening->step();
            if (not device and device.error() == Errc::busy)
            {
                return std::unexpected(Failure{"", false, true});
            }
            return source_of<S>(std::move(device), id, node);
        };
        return Pending{local, node, step, [opening] { return opening->ready_at(); }};
    }

    // Only this node: discovery would scan every camera each second one is missing.
    result<Pending, Failure> open_source(std::string const& id, Local const& local, std::span<Node const> taken)
    {
        auto node = node_at(id);
        if (not node)
        {
            return std::unexpected(Failure{node.error(), false});
        }
        if (std::ranges::find(taken, node->number, &Node::number) != taken.end())
        {
            return std::unexpected(Failure{std::format("{} is already served", id), true});
        }
        std::error_code ignored;
        std::string const subsystem
            = fs::read_symlink(std::format("/sys/dev/char/{}:{}/subsystem", major(node->number), minor(node->number)), ignored).filename();
        if (subsystem == "usb")
        {
            return pending_of<playerone::Stream>(playerone::Device::open(id), id, local, *node);
        }
        if (subsystem != "video4linux")
        {
            return std::unexpected(Failure{std::format("{}: not a UVC, RealSense or Player One camera", id), true});
        }
        auto realsense = realsense::Device::open(id);
        if (realsense or realsense.error() != Errc::not_available)
        {
            return pending_of<realsense::Stream>(std::move(realsense), id, local, *node);
        }
        auto step = [id, node = *node] { return source_of<uvc::Stream>(uvc::Device::open(id), id, node); };
        return Pending{local, *node, step, [] { return steady_clock::time_point::min(); }};
    }

    std::string value_of(genapi::NodeMap& features, std::string_view name)
    {
        auto text = [](auto const& value) -> std::string
        {
            if (not value)
            {
                return value.error().message();
            }
            return std::format("{}", *value);
        };
        if (auto* node = features.get<genapi::Integer>(name))
        {
            return text(node->get());
        }
        if (auto* node = features.get<genapi::Float>(name))
        {
            return text(node->get());
        }
        if (auto* node = features.get<genapi::Enumeration>(name))
        {
            return text(node->get());
        }
        if (auto* node = features.get<genapi::String>(name))
        {
            return text(node->get());
        }
        return "absent";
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

    struct Served
    {
        Source source;
        std::unique_ptr<gev::Bridge> bridge; // last: it holds references into source
        gev::Bridge::Counters last{};
        Pacing pacing{};
    };

    struct Camera
    {
        CameraConfig const& config;
        std::optional<Pending> pending;
        std::optional<Served> served; // empty while the camera is missing or after it failed
        std::string failure;
        bool starting{true};          // until the first open ends: a configuration error exits
        bool abandoned{false};        // a configuration error once serving
    };

    result<Pending, Failure> start(Camera const& camera, std::span<Camera const> cameras)
    {
        // An adapter can come back under a new index.
        auto local = local_interface(camera.config.address);
        if (not local)
        {
            return std::unexpected(Failure{local.error(), false});
        }
        std::array<Node, MAX_CAMERAS> nodes{};
        std::size_t count = 0;
        for (Camera const& other : cameras)
        {
            if (other.served)
            {
                nodes[count] = other.served->source.node;
                ++count;
            }
            else if (other.pending)
            {
                nodes[count] = other.pending->node;
                ++count;
            }
        }
        return open_source(camera.config.id, *local, std::span{nodes}.first(count));
    }

    result<Served, Failure> serve(Camera const& camera, Config const& config, Local const& local, result<Source, Failure> source)
    {
        if (not source)
        {
            return std::unexpected(source.error());
        }
        genapi::NodeMap& features = *source->features;
        for (Setting const& setting : camera.config.settings)
        {
            auto applied = genapi::set_from_text(features, setting.feature, setting.value);
            if (not applied)
            {
                return std::unexpected(Failure{applied.error().detail, not transient(applied.error().code)});
            }
        }
        std::println("{}: {} PixelFormat {} Width {} Height {} AcquisitionFrameRate {} ExposureAuto {}", camera.config.name,
                     camera.config.id, value_of(features, "PixelFormat"), value_of(features, "Width"), value_of(features, "Height"),
                     value_of(features, "AcquisitionFrameRate"), value_of(features, "ExposureAuto"));

        gev::BridgeOptions options;
        options.queued = static_cast<std::size_t>(config.buffers);
        options.server.resend_history = static_cast<std::size_t>(config.resend_frames);
        options.server.max_packet_size = static_cast<uint16_t>(std::min<uint32_t>(local.mtu, static_cast<uint32_t>(config.max_packet_size)));
        DeviceInfo& info = options.server.identity.info;
        info.vendor = text_of(features, "DeviceVendorName", "KickCam");
        info.model = text_of(features, "DeviceModelName", "bridge");
        info.version = text_of(features, "DeviceVersion", KICKCAM_GIT_DESCRIBE);
        info.serial = camera.config.serial;
        info.user_name = camera.config.name;
        options.server.identity.control = {camera.config.address, gev::GVCP_PORT, local.index};
        options.server.identity.netmask = local.netmask;
        options.server.priority = config.priority;
        options.server.dscp = static_cast<uint8_t>(config.dscp);
        int64_t mbits = config.pace_rate;
        if (mbits < 0)
        {
            mbits = link_speed(local.name) / 2;
        }
        options.server.pace_rate = static_cast<uint64_t>(mbits) * 1'000'000 / 8;
        std::string pacing = "packets in bursts";
        if (mbits > 0)
        {
            pacing = std::format("packets paced at {} Mbit/s", mbits);
        }
        else if (config.pace_rate < 0)
        {
            pacing = std::format("packets in bursts ({} reports no link speed)", local.name);
        }

        Served served{std::move(*source), nullptr, {}};
        gev::BridgeSource const bridged{*served.source.device, *served.source.features, served.source.open_stream};
        auto bridge = gev::Bridge::open(bridged, options);
        if (not bridge)
        {
            return std::unexpected(Failure{std::format("bridge: {} {}", bridge.error().code.message(), bridge.error().detail), false});
        }
        served.bridge = std::move(*bridge);
        std::println("{}: served as {} serial {} at {}, packets up to {} bytes, {}", camera.config.name, tools::name_of(info),
                     info.serial, gev::to_string(camera.config.address), options.server.max_packet_size, pacing);
        return served;
    }

    void retry_later(Camera& camera, std::string message)
    {
        if (message != camera.failure)
        {
            std::println(stderr, "{}: {}; retrying every second", camera.config.name, message);
            camera.failure = std::move(message);
        }
    }

    void give_up(Camera& camera, Failure const& failure)
    {
        if (failure.configuration)
        {
            std::println(stderr, "{}: {}; no longer retried", camera.config.name, failure.message);
            camera.abandoned = true;
            return;
        }
        retry_later(camera, failure.message);
    }

    // Steps the camera's open, then serves it. False for a configuration error before the first open ended.
    bool advance(Camera& camera, Config const& config)
    {
        Pending& pending = *camera.pending;
        auto source = pending.step();
        if (not source and source.error().busy)
        {
            auto const now = steady_clock::now();
            pending.due = pending.ready_at();
            if (pending.due <= now)
            {
                pending.due = now + 10ms;
            }
            return true;
        }
        auto served = serve(camera, config, pending.local, std::move(source));
        camera.pending.reset();
        bool const starting = std::exchange(camera.starting, false);
        if (served)
        {
            camera.served = std::move(*served);
            camera.failure.clear();
            return true;
        }
        if (starting and served.error().configuration)
        {
            std::println(stderr, "{}: {}", camera.config.name, served.error().message);
            return false;
        }
        give_up(camera, served.error());
        return true;
    }

    // A stopped stream has no descriptor to report an unplug.
    bool present(Camera const& camera)
    {
        auto node = node_at(camera.config.id);
        return node and *node == camera.served->source.node;
    }

    // When the source exceeds the pacing rate, each new frame forces the previous one out in a burst.
    void check_pacing(Camera& camera)
    {
        Served& served = *camera.served;
        gev::Bridge::Counters const counters = served.bridge->counters();
        if (pace_too_low(served.pacing, counters.frames, counters.overruns))
        {
            std::println(stderr, "{}: frames arrive before the previous one is paced out; raise --pace-rate, or 0 to "
                                 "send in bursts", camera.config.name);
        }
    }

    void print_stats(Camera& camera, double seconds)
    {
        Served& served = *camera.served;
        gev::Bridge::Counters const now = served.bridge->counters();
        gev::Bridge::Counters const& last = served.last;
        double const frames = static_cast<double>(now.frames - last.frames) / seconds;
        double const megabytes = static_cast<double>(now.bytes - last.bytes) / seconds / 1e6;
        std::println("{}: {:.1f} fps, {:.2f} MB/s, dropped {} incomplete {} unsent {} source gaps, {} overruns", camera.config.name,
                     frames, megabytes, now.incomplete - last.incomplete, now.unsent - last.unsent, now.source_gaps - last.source_gaps,
                     now.overruns - last.overruns);
        served.last = now;
    }
}

int main(int argc, char* argv[])
{
    std::span<char* const> const arguments{argv + 1, static_cast<std::size_t>(argc - 1)};
    if (std::ranges::any_of(arguments, [](char const* argument) { return std::string_view{argument} == "--help"; }))
    {
        usage();
        return 0;
    }
    if (std::ranges::any_of(arguments, [](char const* argument) { return std::string_view{argument} == "--version"; }))
    {
        std::println("{}", KICKCAM_GIT_DESCRIBE);
        return 0;
    }
    auto config = parse(arguments);
    if (not config)
    {
        std::println(stderr, "{}", config.error());
        usage();
        return 2;
    }

    std::vector<Camera> cameras;
    cameras.reserve(config->cameras.size());
    for (CameraConfig const& camera : config->cameras)
    {
        auto local = local_interface(camera.address);
        if (not local)
        {
            std::println(stderr, "{}: {}", camera.name, local.error());
            return 1;
        }
        cameras.push_back({camera, std::nullopt, std::nullopt, {}});
    }
    for (Camera& camera : cameras)
    {
        auto pending = start(camera, cameras);
        if (pending)
        {
            camera.pending = std::move(*pending);
        }
        else if (pending.error().configuration)
        {
            std::println(stderr, "{}: {}", camera.config.name, pending.error().message);
            return 1;
        }
        else
        {
            camera.starting = false;
            retry_later(camera, pending.error().message);
        }
    }

    struct sigaction action{};
    action.sa_handler = stop;
    ::sigaction(SIGINT, &action, nullptr);
    ::sigaction(SIGTERM, &action, nullptr);

    std::array<Readiness, MAX_CAMERAS> set{};
    std::array<bool, MAX_CAMERAS> ready{};
    std::array<Camera*, MAX_CAMERAS> owners{};
    auto last_stats = steady_clock::now();
    auto housekeeping = last_stats + 1s;
    while (stopping == 0)
    {
        std::size_t count = 0;
        for (Camera& camera : cameras)
        {
            if (camera.served)
            {
                set[count] = readiness(*camera.served->bridge);
                owners[count] = &camera;
                ++count;
            }
            else if (camera.pending)
            {
                set[count] = Readiness{{}, camera.pending->due};
                owners[count] = &camera;
                ++count;
            }
        }
        auto waited = wait_any(std::span{set}.first(count), std::span{ready}.first(count), housekeeping);
        if (not waited)
        {
            std::println(stderr, "wait: {}", waited.error().message());
            return 1;
        }

        for (std::size_t i = 0; i < count; ++i)
        {
            if (not ready[i])
            {
                continue;
            }
            Camera& camera = *owners[i];
            if (camera.pending)
            {
                if (not advance(camera, *config))
                {
                    return 1;
                }
                continue;
            }
            auto stepped = camera.served->bridge->step();
            if (not stepped)
            {
                std::println(stderr, "{}: {}; no longer served", camera.config.name, stepped.error().message());
                camera.served.reset();
            }
        }

        auto const now = steady_clock::now();
        if (now < housekeeping)
        {
            continue;
        }
        if (config->stats)
        {
            double const seconds = std::chrono::duration<double>(now - last_stats).count();
            for (Camera& camera : cameras)
            {
                if (camera.served)
                {
                    print_stats(camera, seconds);
                }
            }
        }
        last_stats = now;
        for (Camera& camera : cameras)
        {
            if (camera.served)
            {
                check_pacing(camera);
            }
            if (camera.served and not present(camera))
            {
                std::println(stderr, "{}: {} is gone; no longer served", camera.config.name, camera.config.id);
                camera.served.reset();
            }
            if (camera.served or camera.pending or camera.abandoned)
            {
                continue;
            }
            auto pending = start(camera, cameras);
            if (not pending)
            {
                give_up(camera, pending.error());
                continue;
            }
            camera.pending = std::move(*pending);
        }
        while (housekeeping <= steady_clock::now())
        {
            housekeeping += 1s;
        }
    }
    return 0;
}
