#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/stat.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <format>
#include <string_view>

#include "Serving.h"

namespace kickcam::bridge
{
    namespace
    {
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
                if (not value.starts_with('/'))
                {
                    return std::unexpected(std::format("--camera {}: expected a device path", value));
                }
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
        // gev::Bridge also holds one buffer for the frame being paced out.
        if (config.buffers < 1 or config.buffers + config.resend_frames + 1 > static_cast<int>(MAX_BUFFERS))
        {
            return std::unexpected(std::format("--buffers must be at least 1 and --buffers + --resend-frames at most {}",
                                               MAX_BUFFERS - 1));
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

    result<Node, std::string> node_at(std::string const& path)
    {
        struct stat status{};
        if (::stat(path.c_str(), &status) < 0)
        {
            return std::unexpected(std::format("{}: {}", path, std::strerror(errno)));
        }
        return Node{status.st_rdev, status.st_dev, status.st_ino};
    }

    bool transient(std::error_code code)
    {
        if (code.category() != error_category())
        {
            return true;
        }
        return code == Errc::busy or code == Errc::timeout or code == Errc::device_lost or code == Errc::protocol_error;
    }

    bool pace_too_low(Pacing& pacing, uint64_t frames, uint64_t overruns)
    {
        uint64_t const sent = frames - pacing.frames;
        uint64_t const overran = overruns - pacing.overruns;
        pacing.frames = frames;
        pacing.overruns = overruns;
        if (sent > 0 and overran * 2 > sent)
        {
            ++pacing.streak;
        }
        else
        {
            pacing.streak = 0;
        }
        if (pacing.warned or pacing.streak < SUSTAINED_OVERRUNS)
        {
            return false;
        }
        pacing.warned = true;
        return true;
    }
}
