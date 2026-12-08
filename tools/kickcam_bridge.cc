#include <sys/stat.h>
#include <sys/sysmacros.h>

#include <algorithm>
#include <array>
#include <csignal>
#include <filesystem>
#include <format>
#include <fstream>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Readiness.h"
#include "kickcam/camera.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/gev/Network.h"
#include "kickcam/gev/Serving.h"
#include "kickcam/version.h"

#include "Options.h"

using namespace kickcam;
using namespace kickcam::bridge;
namespace fs = std::filesystem;

namespace
{
    volatile std::sig_atomic_t stopping = 0;

    void stop(int)
    {
        stopping = 1;
    }

    void usage()
    {
        std::println(stderr, "usage: kickcam_bridge [--max-packet-size N] [--buffers N] [--resend-frames K] [--priority P] [--dscp D]\n"
                             "                      [--pace-rate MBITS] [--stats] [--verbose]\n"
                             "                      --camera ID --address IP --name NAME [--serial S] [--set FEATURE=VALUE]...\n"
                             "                     [--camera ID --address IP --name NAME [--serial S] [--set FEATURE=VALUE]...]...\n"
                             "Serves each camera as a GigE Vision device on its own local IPv4 address. ID is a camera spec\n"
                             "(uvc:/dev/video0, playerone:4-1, ...) or a device path: a UVC, RealSense or Player One video node,\n"
                             "udev link or USB node. Options after --camera apply to it. --verbose timestamps each open step and\n"
                             "setting.");
    }

    // Detected at each open: a replug can bring another camera to a udev link.
    result<std::unique_ptr<Opening<AnyCamera, Error>>, Error> open_path(std::string const& path, CameraOptions const& options)
    {
        struct stat status{};
        if (::stat(path.c_str(), &status) < 0)
        {
            return std::unexpected(Error{make_error_code(Errc::device_lost), path});
        }
        fs::path const device = std::format("/sys/dev/char/{}:{}", major(status.st_rdev), minor(status.st_rdev));
        std::error_code ignored;
        std::string const subsystem = fs::read_symlink(device / "subsystem", ignored).filename();
        if (subsystem == "usb")
        {
            return AnyCamera::open("playerone:" + path, options);
        }
        if (subsystem != "video4linux")
        {
            return std::unexpected(Error{make_error_code(Errc::not_available), "not a UVC, RealSense or Player One camera"});
        }
        std::string vendor;
        std::ifstream{device / "device" / ".." / "idVendor"} >> vendor;
        if (vendor == "8086")
        {
            auto realsense = AnyCamera::open("realsense:" + path, options);
            if (realsense or realsense.error().code != Errc::not_available)
            {
                return realsense;
            }
        }
        return AnyCamera::open("uvc:" + path, options);
    }

    bool local(gev::Ipv4 address)
    {
        auto interfaces = gev::interfaces();
        if (not interfaces)
        {
            return false;
        }
        return std::ranges::any_of(*interfaces, [&](gev::Interface const& interface)
        {
            return std::ranges::contains(interface.addresses, address, &gev::InterfaceAddress::address);
        });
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

    struct Watched
    {
        std::string name;
        std::string id;
        std::string failure{};
        bool settled{false}; // the first open ended: a configuration error no longer exits
        gev::Bridge::Counters last{};
    };

    void print_stats(Watched& watched, gev::Bridge& bridge, double seconds)
    {
        gev::Bridge::Counters const now = bridge.counters();
        gev::Bridge::Counters const& last = watched.last;
        double const frames = static_cast<double>(now.frames - last.frames) / seconds;
        double const megabytes = static_cast<double>(now.bytes - last.bytes) / seconds / 1e6;
        std::println("{}: {:.1f} fps, {:.2f} MB/s, dropped {} incomplete {} unsent {} source gaps, {} overruns", watched.name,
                     frames, megabytes, now.incomplete - last.incomplete, now.unsent - last.unsent, now.source_gaps - last.source_gaps,
                     now.overruns - last.overruns);
        watched.last = now;
    }

    // False for a configuration error before the source's first open ended.
    bool report(gev::ServingEvent const& event, Watched& watched, gev::Serving& serving, std::string const& stamp)
    {
        using Kind = gev::ServingEvent::Kind;
        switch (event.kind)
        {
            case Kind::progress:
            {
                if (not stamp.empty())
                {
                    std::println("{}{}: {}", stamp, watched.name, event.detail);
                }
                return true;
            }
            case Kind::serving:
            {
                // A later event of the same step can have closed it.
                if (AnyCamera* camera = serving.camera(event.source))
                {
                    genapi::NodeMap& features = camera->features();
                    std::println("{}{}: {} PixelFormat {} Width {} Height {} AcquisitionFrameRate {} ExposureAuto {}", stamp, watched.name,
                                 watched.id, value_of(features, "PixelFormat"), value_of(features, "Width"), value_of(features, "Height"),
                                 value_of(features, "AcquisitionFrameRate"), value_of(features, "ExposureAuto"));
                }
                std::println("{}{}: served as {}", stamp, watched.name, event.detail);
                watched.failure.clear();
                watched.last = {};
                break;
            }
            case Kind::retrying:
            {
                if (event.detail != watched.failure)
                {
                    std::println(stderr, "{}{}: {}; retrying every second", stamp, watched.name, event.detail);
                    watched.failure = event.detail;
                }
                break;
            }
            case Kind::stopped:
            {
                std::println(stderr, "{}{}: {}; no longer served", stamp, watched.name, event.detail);
                break;
            }
            case Kind::abandoned:
            {
                if (not watched.settled)
                {
                    std::println(stderr, "{}{}: {}", stamp, watched.name, event.detail);
                    return false;
                }
                std::println(stderr, "{}{}: {}; no longer retried", stamp, watched.name, event.detail);
                break;
            }
            case Kind::pacing:
            {
                std::println(stderr, "{}{}: {}; raise --pace-rate, or 0 to send in bursts", stamp, watched.name, event.detail);
                break;
            }
        }
        watched.settled = true;
        return true;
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

    std::vector<Watched> watched;
    for (gev::ServedSource& source : config->sources)
    {
        // Checked only at startup: once serving, a missing address is retried.
        if (source.address != gev::Ipv4{} and not local(source.address))
        {
            std::println(stderr, "{}: {} is not a local address", source.name, gev::to_string(source.address));
            return 1;
        }
        if (source.spec.starts_with('/'))
        {
            source.open = [path = source.spec, options = config->options.camera] { return open_path(path, options); };
        }
        watched.push_back({source.name, source.spec});
    }
    auto serving = gev::Serving::open(std::move(config->sources), config->options);
    if (not serving)
    {
        std::println(stderr, "{}", serving.error().detail);
        usage();
        return 2;
    }

    struct sigaction action{};
    action.sa_handler = stop;
    ::sigaction(SIGINT, &action, nullptr);
    ::sigaction(SIGTERM, &action, nullptr);

    auto const launch = steady_clock::now();
    auto last_stats = launch;
    auto stats_at = launch + 1s;
    std::array<bool, 1> ready{};
    while (stopping == 0)
    {
        std::array const set{readiness(*serving)};
        auto waited = wait_any(set, ready, stats_at);
        if (not waited)
        {
            std::println(stderr, "wait: {}", waited.error().message());
            return 1;
        }
        auto stepped = serving->step();
        if (not stepped)
        {
            std::println(stderr, "step: {}", stepped.error().message());
            return 1;
        }
        for (gev::ServingEvent const& event : serving->events())
        {
            std::string stamp;
            if (config->verbose)
            {
                stamp = std::format("[{:8.3f}] ", std::chrono::duration<double>(event.at - launch).count());
            }
            if (not report(event, watched[event.source], *serving, stamp))
            {
                return 1;
            }
        }

        auto const now = steady_clock::now();
        if (now < stats_at)
        {
            continue;
        }
        if (config->stats)
        {
            double const seconds = std::chrono::duration<double>(now - last_stats).count();
            for (std::size_t i = 0; i < watched.size(); ++i)
            {
                if (auto* bridge = serving->bridge(i))
                {
                    print_stats(watched[i], *bridge, seconds);
                }
            }
        }
        last_stats = now;
        while (stats_at <= now)
        {
            stats_at += 1s;
        }
    }
    return 0;
}
