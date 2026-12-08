#include <arpa/inet.h>
#include <netinet/in.h>

#include <charconv>
#include <format>
#include <string_view>

#include "Options.h"

namespace kickcam::bridge
{
    namespace
    {
        constexpr int MAX_BUFFERS = 32;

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
            if (option == "--verbose")
            {
                config.verbose = true;
                continue;
            }
            if (i + 1 >= arguments.size())
            {
                return std::unexpected(std::format("{}: missing value", option));
            }
            std::string_view const value = arguments[++i];
            gev::ServedSource* source = nullptr;
            if (not config.sources.empty())
            {
                source = &config.sources.back();
            }
            bool const global = option == "--max-packet-size" or option == "--buffers" or option == "--resend-frames" or option == "--priority"
                                or option == "--dscp" or option == "--pace-rate";
            if (global and source != nullptr)
            {
                return std::unexpected(std::format("{} goes before the first --camera", option));
            }
            if (not global and option != "--camera" and source == nullptr)
            {
                return std::unexpected(std::format("{}: unknown option, or before the first --camera", option));
            }

            result<int, std::string> parsed{0};
            if (option == "--max-packet-size")
            {
                parsed = number(option, value, 0, 65535);
                config.options.bridge.server.max_packet_size = static_cast<uint16_t>(parsed.value_or(0));
            }
            else if (option == "--buffers")
            {
                parsed = number(option, value, 0, MAX_BUFFERS);
                config.options.bridge.queued = static_cast<std::size_t>(parsed.value_or(0));
            }
            else if (option == "--resend-frames")
            {
                parsed = number(option, value, 0, MAX_BUFFERS);
                config.options.bridge.server.resend_history = static_cast<std::size_t>(parsed.value_or(0));
            }
            else if (option == "--priority")
            {
                parsed = number(option, value, 0, 15);
                config.options.bridge.server.priority = parsed.value_or(0);
            }
            else if (option == "--dscp")
            {
                parsed = number(option, value, 0, 63);
                config.options.bridge.server.dscp = static_cast<uint8_t>(parsed.value_or(0));
            }
            else if (option == "--pace-rate")
            {
                parsed = number(option, value, 0, 400'000);
                config.options.pace_rate = int64_t{parsed.value_or(0)} * 1'000'000 / 8;
            }
            else if (option == "--camera")
            {
                if (not value.starts_with('/') and value.find(':') == std::string_view::npos)
                {
                    return std::unexpected(std::format("--camera {}: expected a device path or <transport>:<camera>", value));
                }
                config.sources.push_back({std::string{value}});
            }
            else if (option == "--address")
            {
                if (::inet_pton(AF_INET, std::string{value}.c_str(), source->address.bytes.data()) != 1)
                {
                    return std::unexpected(std::format("--address: {} is not an IPv4 address", value));
                }
            }
            else if (option == "--name")
            {
                source->name = value;
            }
            else if (option == "--serial")
            {
                source->serial = value;
            }
            else if (option == "--set")
            {
                auto const equal = value.find('=');
                if (equal == std::string_view::npos or equal == 0)
                {
                    return std::unexpected(std::format("--set {}: expected FEATURE=VALUE", value));
                }
                source->settings.push_back({std::string{value.substr(0, equal)}, std::string{value.substr(equal + 1)}});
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

        if (config.sources.empty())
        {
            return std::unexpected(std::string{"no --camera"});
        }
        return config;
    }
}
