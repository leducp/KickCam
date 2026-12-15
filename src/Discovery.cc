#include <net/if.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <iterator>
#include <string_view>
#include <utility>

#include "Listing.h"
#include "kickcam/Discovery.h"
#include "kickcam/gev/Address.h"

namespace kickcam
{
    namespace
    {
        constexpr std::array<std::string_view, 6> TRANSPORTS{"gev", "uvc", "realsense", "playerone", "touptek", "u3v"};

        void take(result<std::vector<Discovered>> found, std::string_view transport, Discovery& all)
        {
            if (not found)
            {
                all.errors.push_back({found.error().code, std::format("{} discovery", transport)});
                return;
            }
            std::ranges::move(*found, std::back_inserter(all.cameras));
        }

        result<std::vector<Discovered>> discover_gev(milliseconds timeout)
        {
            return gev::discover(timeout).transform([](std::vector<gev::Discovered> const& devices)
            {
                std::vector<Discovered> cameras;
                for (gev::Discovered const& device : devices)
                {
                    cameras.push_back(discovered(device));
                }
                return cameras;
            });
        }

        void discover_local([[maybe_unused]] Discovery& all)
        {
#if defined(__linux__)
            auto sources = uvc::discover();
            if (sources)
            {
                realsense::claim(*sources);
            }
            take(std::move(sources), "UVC", all);
            take(playerone::discover(), "Player One", all);
            take(touptek::discover(), "Touptek", all);
            take(u3v::discover(), "USB3 Vision", all);
#endif
        }
    }

    Discovered discovered(gev::Discovered const& device)
    {
        std::string const address = gev::to_string(device.control.address);
        std::string const mac = gev::to_string(device.mac);
        Discovered camera{"gev:" + address, device.info, address, {}, "MAC " + mac, {mac}};
        if (device.control.port != gev::GVCP_PORT)
        {
            camera.spec += std::format(":{}", device.control.port);
        }
        char name[IF_NAMESIZE]{};
        if (::if_indextoname(device.control.interface_index, name) != nullptr)
        {
            camera.spec += std::format("%{}", std::string_view{name});
            camera.detail += std::format(" on {}", std::string_view{name});
        }
        return camera;
    }

    bool answers(Discovered const& camera, std::string_view wanted)
    {
        auto const named = [wanted](std::string const& name) { return not name.empty() and wanted == name; };
        return wanted == std::string_view{camera.spec}.substr(camera.spec.find(':') + 1) or named(camera.location)
               or named(camera.info.serial) or named(camera.info.user_name)
               or (not camera.source.empty() and wanted == camera.location + "/" + camera.source)
               or std::ranges::contains(camera.aliases, wanted);
    }

    Discovery discover(milliseconds gev_timeout)
    {
        Discovery all;
        take(discover_gev(gev_timeout), "GigE Vision", all);
        discover_local(all);
        return all;
    }

    Discovered fake_camera(std::string_view directory)
    {
        std::string detail = "test patterns";
        if (not directory.empty())
        {
            detail = "image playback";
        }
        return {.spec = std::format("fake:{}", directory), .info = {"KickCam", "Fake camera", {}, {}, {}},
                .location = std::string{directory}, .detail = std::move(detail)};
    }

    result<Discovered> find(std::string_view id, milliseconds gev_timeout)
    {
        if (id.starts_with("fake:"))
        {
            return fake_camera(id.substr(5));
        }
        std::string transport;
        std::string wanted{id};
        std::size_t const colon = id.find(':');
        if (colon != std::string_view::npos and std::ranges::contains(TRANSPORTS, id.substr(0, colon)))
        {
            transport = id.substr(0, colon);
            wanted = id.substr(colon + 1);
        }

        Discovery all;
        if (transport != "gev")
        {
            discover_local(all);
            std::string node;
            if (wanted.starts_with('/'))
            {
                std::error_code ignored;
                node = std::filesystem::canonical(wanted, ignored).string();
            }
            for (Discovered& camera : all.cameras)
            {
                bool const listed = answers(camera, wanted) or (not node.empty() and answers(camera, node));
                if (listed and (transport.empty() or camera.spec.starts_with(transport + ":")))
                {
                    return std::move(camera);
                }
            }
            if (wanted.starts_with('/'))
            {
                if (transport.empty())
                {
                    transport = "uvc";
                }
                return Discovered{.spec = std::format("{}:{}", transport, wanted)};
            }
        }
        if (transport.empty() or transport == "gev")
        {
            all.cameras.clear();
            take(discover_gev(gev_timeout), "GigE Vision", all);
            for (Discovered& camera : all.cameras)
            {
                if (answers(camera, wanted))
                {
                    return std::move(camera);
                }
            }

            // Discovery broadcasts cannot reach a device behind a router.
            auto endpoint = gev::to_endpoint(wanted);
            if (endpoint)
            {
                auto device = gev::discover(*endpoint, gev_timeout);
                if (not device)
                {
                    return std::unexpected(Error{device.error().code, wanted});
                }
                return discovered(*device);
            }
        }

        std::string detail = std::format("no camera matches {}", id);
        for (Error const& error : all.errors)
        {
            detail += "; " + error.message();
        }
        return make_unexpected(Errc::device_lost, std::move(detail));
    }

    std::string name_of(DeviceInfo const& info)
    {
        if (info.vendor.empty() or info.vendor == info.model)
        {
            return info.model;
        }
        return info.vendor + " " + info.model;
    }
}
