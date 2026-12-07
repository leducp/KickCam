#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <csignal>
#include <cstring>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "kickcam/Device.h"
#include "kickcam/Error.h"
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

#include "find_device.h"

using namespace kickcam;

namespace
{
    constexpr std::size_t MAX_CAMERAS = 10;
    constexpr std::size_t MAX_BUFFERS = 32;
    constexpr std::size_t MAX_IDENTITY = 16;
    constexpr int MIN_PACKET_SIZE = 576;

    volatile std::sig_atomic_t stopping = 0;

    void stop(int)
    {
        stopping = 1;
    }

    struct Setting
    {
        std::string feature;
        std::string value;
    };

    struct CameraConfig
    {
        std::string id;
        gev::Ipv4 address;
        std::string name;
        std::string serial;
        std::vector<Setting> settings;
    };

    struct Config
    {
        int max_packet_size{65535};
        int buffers{4};
        int resend_frames{2};
        int priority{-1};
        int dscp{0};
        int pace_rate{-1}; // Mbit/s; -1 for half the link speed
        bool stats{false};
        std::vector<CameraConfig> cameras;
    };

    void usage()
    {
        std::println(stderr, "usage: kickcam_bridge [--max-packet-size N] [--buffers N] [--resend-frames K] [--priority P] [--dscp D]\n"
                             "                      [--pace-rate MBITS] [--stats]\n"
                             "                      --camera ID --address IP --name NAME [--serial S] [--set FEATURE=VALUE]...\n"
                             "                     [--camera ID --address IP --name NAME [--serial S] [--set FEATURE=VALUE]...]...\n"
                             "Serves each camera (UVC, RealSense or Player One: a video node, udev link or USB node as kickcam_dump\n"
                             "takes it) as a GigE Vision device on its own local IPv4 address. Options after --camera apply to it.");
    }

    result<int, std::string> number(std::string_view option, std::string_view text, int min, int max)
    {
        int value = 0;
        auto const [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (error != std::errc{} or end != text.data() + text.size() or value < min or value > max)
        {
            return std::unexpected(std::format("{}: {} is not a number in {}..{}", option, text, min, max));
        }
        return value;
    }

    bool printable(std::string_view text)
    {
        return std::ranges::all_of(text, [](char c) { return c >= 0x20 and c < 0x7F; });
    }

    result<Config, std::string> parse(std::span<char* const> arguments)
    {
        Config config;
        for (std::size_t i = 0; i < arguments.size(); ++i)
        {
            std::string_view const option = arguments[i];
            if (option == "--stats")
            {
                config.stats = true;
                continue;
            }
            if (i + 1 >= arguments.size())
            {
                return std::unexpected(std::format("{}: missing value", option));
            }
            std::string_view const value = arguments[++i];
            CameraConfig* camera = nullptr;
            if (not config.cameras.empty())
            {
                camera = &config.cameras.back();
            }
            bool const global = option == "--max-packet-size" or option == "--buffers" or option == "--resend-frames" or option == "--priority"
                                or option == "--dscp" or option == "--pace-rate";
            if (global and camera != nullptr)
            {
                return std::unexpected(std::format("{} goes before the first --camera", option));
            }
            if (not global and option != "--camera" and camera == nullptr)
            {
                return std::unexpected(std::format("{}: unknown option, or before the first --camera", option));
            }

            result<int, std::string> parsed{0};
            if (option == "--max-packet-size")
            {
                parsed = number(option, value, MIN_PACKET_SIZE, 65535);
                config.max_packet_size = parsed.value_or(0);
            }
            else if (option == "--buffers")
            {
                parsed = number(option, value, 0, MAX_BUFFERS);
                config.buffers = parsed.value_or(0);
            }
            else if (option == "--resend-frames")
            {
                parsed = number(option, value, 0, MAX_BUFFERS);
                config.resend_frames = parsed.value_or(0);
            }
            else if (option == "--priority")
            {
                parsed = number(option, value, 0, 15);
                config.priority = parsed.value_or(0);
            }
            else if (option == "--dscp")
            {
                parsed = number(option, value, 0, 63);
                config.dscp = parsed.value_or(0);
            }
            else if (option == "--pace-rate")
            {
                parsed = number(option, value, 0, 400'000);
                config.pace_rate = parsed.value_or(0);
            }
            else if (option == "--camera")
            {
                config.cameras.push_back({std::string{value}, {}, {}, {}, {}});
            }
            else if (option == "--address")
            {
                if (::inet_pton(AF_INET, std::string{value}.c_str(), camera->address.bytes.data()) != 1)
                {
                    return std::unexpected(std::format("--address: {} is not an IPv4 address", value));
                }
            }
            else if (option == "--name")
            {
                camera->name = value;
            }
            else if (option == "--serial")
            {
                camera->serial = value;
            }
            else if (option == "--set")
            {
                auto const equal = value.find('=');
                if (equal == std::string_view::npos or equal == 0)
                {
                    return std::unexpected(std::format("--set {}: expected FEATURE=VALUE", value));
                }
                camera->settings.push_back({std::string{value.substr(0, equal)}, std::string{value.substr(equal + 1)}});
            }
            else
            {
                return std::unexpected(std::format("{}: unknown option", option));
            }
            if (not parsed)
            {
                return std::unexpected(parsed.error());
            }
        }

        if (config.cameras.empty())
        {
            return std::unexpected(std::string{"no --camera"});
        }
        if (config.cameras.size() > MAX_CAMERAS)
        {
            return std::unexpected(std::format("at most {} cameras", MAX_CAMERAS));
        }
        int const buffers = config.buffers + config.resend_frames;
        if (buffers < 1 or buffers > static_cast<int>(MAX_BUFFERS))
        {
            return std::unexpected(std::format("--buffers + --resend-frames must be in 1..{}", MAX_BUFFERS));
        }
        for (std::size_t i = 0; i < config.cameras.size(); ++i)
        {
            CameraConfig& camera = config.cameras[i];
            if (camera.address == gev::Ipv4{})
            {
                return std::unexpected(std::format("{}: no --address", camera.id));
            }
            if (camera.name.empty())
            {
                return std::unexpected(std::format("{}: no --name", camera.id));
            }
            if (camera.serial.empty())
            {
                camera.serial = camera.name;
            }
            for (std::string const& text : {camera.name, camera.serial})
            {
                if (text.size() > MAX_IDENTITY or not printable(text))
                {
                    return std::unexpected(std::format("{}: at most {} printable ASCII bytes", text, MAX_IDENTITY));
                }
            }
            for (std::size_t k = 0; k < i; ++k)
            {
                CameraConfig const& other = config.cameras[k];
                if (other.address == camera.address)
                {
                    return std::unexpected(std::format("{} and {} share the address {}", other.id, camera.id, gev::to_string(camera.address)));
                }
                if (other.name == camera.name or other.serial == camera.serial)
                {
                    return std::unexpected(std::format("{} and {} share a name or serial", other.id, camera.id));
                }
            }
        }
        return config;
    }

    struct Local
    {
        uint32_t index;
        gev::Ipv4 netmask;
        uint32_t mtu;
        std::string name;
    };

    // In Mbit/s, 0 when the interface reports none (loopback, wifi, link down).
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

    // The up interface that holds the address.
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
        bool configuration; // exits at startup; retried once serving
    };

    struct Source
    {
        std::string node;  // as discovery resolved it: a udev link stays a link, and vanishes on unplug
        dev_t number;      // the node's device number, to refuse a camera served twice and to detect a replug
        std::unique_ptr<kickcam::Device> device;
        std::unique_ptr<genapi::NodeMap> features; // refers to device
        std::function<result<std::unique_ptr<kickcam::Stream>>()> open_stream;
    };

    result<dev_t, std::string> device_number(std::string const& node)
    {
        struct stat status{};
        if (::stat(node.c_str(), &status) < 0)
        {
            return std::unexpected(std::format("{}: {}", node, std::strerror(errno)));
        }
        return status.st_rdev;
    }

    template<typename D, typename S>
    result<Source, Failure> open_as(std::string const& id, std::span<dev_t const> served)
    {
        auto number = device_number(id);
        if (not number)
        {
            return std::unexpected(Failure{number.error(), false});
        }
        if (std::ranges::find(served, *number) != served.end())
        {
            return std::unexpected(Failure{std::format("{} is already served", id), true});
        }
        auto device = D::open(id);
        if (not device)
        {
            return std::unexpected(Failure{std::format("open {}: {}", id, device.error().message()), false});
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
        return Source{id, *number, std::move(*device), std::make_unique<genapi::NodeMap>(std::move(*features)), open_stream};
    }

    result<Source, Failure> open_source(std::string const& wanted, std::span<dev_t const> served)
    {
        // A GigE Vision device is refused anyway: do not wait for discovery answers.
        auto found = tools::find_camera(wanted, 0ms);
        if (not found)
        {
            return std::unexpected(Failure{found.error(), false});
        }
        if (auto const* source = std::get_if<realsense::Discovered>(&*found))
        {
            return open_as<realsense::Device, realsense::Stream>(source->id, served);
        }
        if (auto const* source = std::get_if<uvc::Discovered>(&*found))
        {
            return open_as<uvc::Device, uvc::Stream>(source->id, served);
        }
        if (auto const* camera = std::get_if<playerone::Discovered>(&*found))
        {
            return open_as<playerone::Device, playerone::Stream>(camera->id, served);
        }
        return std::unexpected(Failure{std::format("{}: not a UVC, RealSense or Player One camera", wanted), true});
    }

    result<void, std::string> apply(genapi::NodeMap& features, Setting const& setting)
    {
        std::string_view const text = setting.value;
        char const* const end = text.data() + text.size();
        result<void> done = make_unexpected(Errc::not_available);
        if (auto* node = features.get<genapi::Integer>(setting.feature))
        {
            int64_t value = 0;
            auto const parsed = std::from_chars(text.data(), end, value);
            if (parsed.ec != std::errc{} or parsed.ptr != end)
            {
                return std::unexpected(std::format("{}: {} is not an integer", setting.feature, text));
            }
            done = node->set(value);
        }
        else if (auto* real = features.get<genapi::Float>(setting.feature))
        {
            double value = 0.0;
            auto const parsed = std::from_chars(text.data(), end, value);
            if (parsed.ec != std::errc{} or parsed.ptr != end)
            {
                return std::unexpected(std::format("{}: {} is not a number", setting.feature, text));
            }
            done = real->set(value);
        }
        else if (auto* boolean = features.get<genapi::Boolean>(setting.feature))
        {
            bool const value = text == "1" or text == "true" or text == "True";
            if (not value and text != "0" and text != "false" and text != "False")
            {
                return std::unexpected(std::format("{}: {} is not a boolean", setting.feature, text));
            }
            done = boolean->set(value);
        }
        else if (auto* enumeration = features.get<genapi::Enumeration>(setting.feature))
        {
            done = enumeration->set(text);
        }
        else if (auto* string = features.get<genapi::String>(setting.feature))
        {
            done = string->set(text);
        }
        else if (auto* command = features.get<genapi::Command>(setting.feature))
        {
            done = command->execute();
        }
        if (not done)
        {
            return std::unexpected(std::format("{}={}: {}", setting.feature, text, done.error().message()));
        }
        return {};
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
        uint64_t overruns_seen{0};
        bool overruns_warned{false};
    };

    struct Camera
    {
        CameraConfig const& config;
        Local local;
        std::optional<Served> served; // empty while the camera is missing or after it failed
        std::string failure;          // the last one logged
    };

    result<Served, Failure> serve(Camera const& camera, Config const& config, std::span<Camera const> cameras)
    {
        std::array<dev_t, MAX_CAMERAS> numbers{};
        std::size_t count = 0;
        for (Camera const& other : cameras)
        {
            if (other.served)
            {
                numbers[count] = other.served->source.number;
                ++count;
            }
        }
        auto source = open_source(camera.config.id, std::span{numbers}.first(count));
        if (not source)
        {
            return std::unexpected(source.error());
        }
        genapi::NodeMap& features = *source->features;
        for (Setting const& setting : camera.config.settings)
        {
            auto applied = apply(features, setting);
            if (not applied)
            {
                return std::unexpected(Failure{applied.error(), true});
            }
        }
        std::println("{}: {} PixelFormat {} Width {} Height {} AcquisitionFrameRate {} ExposureAuto {}", camera.config.name,
                     source->node, value_of(features, "PixelFormat"), value_of(features, "Width"), value_of(features, "Height"),
                     value_of(features, "AcquisitionFrameRate"), value_of(features, "ExposureAuto"));

        gev::BridgeOptions options;
        options.queued = static_cast<std::size_t>(config.buffers);
        options.server.resend_history = static_cast<std::size_t>(config.resend_frames);
        options.server.max_packet_size = static_cast<uint16_t>(std::min<uint32_t>(camera.local.mtu, static_cast<uint32_t>(config.max_packet_size)));
        DeviceInfo& info = options.server.identity.info;
        info.vendor = text_of(features, "DeviceVendorName", "KickCam");
        info.model = text_of(features, "DeviceModelName", "bridge");
        info.version = text_of(features, "DeviceVersion", KICKCAM_GIT_DESCRIBE);
        info.serial = camera.config.serial;
        info.user_name = camera.config.name;
        options.server.identity.control = {camera.config.address, gev::GVCP_PORT, camera.local.index};
        options.server.identity.netmask = camera.local.netmask;
        options.server.priority = config.priority;
        options.server.dscp = static_cast<uint8_t>(config.dscp);
        int64_t mbits = config.pace_rate;
        if (mbits < 0)
        {
            mbits = link_speed(camera.local.name) / 2;
        }
        options.server.pace_rate = static_cast<uint64_t>(mbits) * 1'000'000 / 8;
        std::string pacing = "packets in bursts";
        if (mbits > 0)
        {
            pacing = std::format("packets paced at {} Mbit/s", mbits);
        }
        else if (config.pace_rate < 0)
        {
            pacing = std::format("packets in bursts ({} reports no link speed)", camera.local.name);
        }

        Served served{std::move(*source), nullptr, {}};
        gev::BridgeSource const bridged{*served.source.device, *served.source.features, served.source.open_stream};
        auto bridge = gev::Bridge::open(bridged, options);
        if (not bridge)
        {
            return std::unexpected(Failure{std::format("bridge: {} {}", bridge.error().code.message(), bridge.error().detail), false});
        }
        served.bridge = std::move(*bridge);
        std::println("{}: served as {} {} serial {} at {}, packets up to {} bytes, {}", camera.config.name, info.vendor, info.model,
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

    // A stopped stream has no descriptor to report an unplug.
    bool present(Source const& source)
    {
        auto number = device_number(source.node);
        return number and *number == source.number;
    }

    // Overruns burst the rest of a paced frame: once the camera's data rate exceeds the pace rate, every frame does.
    void check_pacing(Camera& camera)
    {
        Served& served = *camera.served;
        uint64_t const overruns = served.bridge->counters().overruns;
        if (overruns > served.overruns_seen and not served.overruns_warned)
        {
            std::println(stderr, "{}: frames arrive before the previous one is paced out; raise --pace-rate, or 0 to "
                                 "send in bursts", camera.config.name);
            served.overruns_warned = true;
        }
        served.overruns_seen = overruns;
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
        cameras.push_back({camera, *local, std::nullopt, {}});
    }
    for (Camera& camera : cameras)
    {
        auto served = serve(camera, *config, cameras);
        if (served)
        {
            camera.served = std::move(*served);
        }
        else if (served.error().configuration)
        {
            std::println(stderr, "{}: {}", camera.config.name, served.error().message);
            return 1;
        }
        else
        {
            retry_later(camera, served.error().message);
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
            if (camera.served and not present(camera.served->source))
            {
                std::println(stderr, "{}: {} is gone; no longer served", camera.config.name, camera.served->source.node);
                camera.served.reset();
            }
            if (camera.served)
            {
                continue;
            }
            auto served = serve(camera, *config, cameras);
            if (not served)
            {
                retry_later(camera, served.error().message);
                continue;
            }
            camera.served = std::move(*served);
            camera.failure.clear();
        }
        while (housekeeping <= steady_clock::now())
        {
            housekeeping += 1s;
        }
    }
    return 0;
}
