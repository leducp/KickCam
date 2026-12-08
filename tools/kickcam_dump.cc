#include <net/if.h>

#include <argparse/argparse.hpp>

#include <concepts>
#include <format>
#include <fstream>
#include <memory>
#include <print>
#include <unordered_set>
#include <variant>
#include <vector>

#include "kickcam/Device.h"
#include "kickcam/Error.h"
#include "kickcam/camera.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/gev/Device.h"
#include "kickcam/gev/Discovery.h"
#include "kickcam/version.h"
#if defined(__linux__)
#include "kickcam/playerone/Device.h"
#include "kickcam/playerone/Discovery.h"
#include "kickcam/realsense/Device.h"
#include "kickcam/realsense/Discovery.h"
#include "kickcam/touptek/Device.h"
#include "kickcam/touptek/Discovery.h"
#include "kickcam/u3v/Device.h"
#include "kickcam/u3v/Discovery.h"
#include "kickcam/uvc/Device.h"
#include "kickcam/uvc/Discovery.h"
#endif

#include "find_device.h"

using namespace kickcam;

namespace
{
    std::string interface_name(uint32_t index)
    {
        char name[IF_NAMESIZE]{};
        if (::if_indextoname(index, name) == nullptr)
        {
            return std::to_string(index);
        }
        return name;
    }

    void list(std::vector<gev::Discovered> const& devices)
    {
        if (devices.empty())
        {
            std::println("No GigE Vision device found");
        }
        for (auto const& device : devices)
        {
            std::println("{} {} serial {} ({}) MAC {} IP {} on {}", device.info.vendor, device.info.model, device.info.serial,
                                     device.info.user_name, to_string(device.mac), to_string(device.control.address),
                                     interface_name(device.control.interface_index));
        }
    }

    std::string access_name(genapi::Access access)
    {
        switch (access)
        {
            case genapi::Access::NI: { return "NI"; }
            case genapi::Access::NA: { return "NA"; }
            case genapi::Access::WO: { return "WO"; }
            case genapi::Access::RO: { return "RO"; }
            case genapi::Access::RW: { return "RW"; }
        }
        return "?";
    }

    template<typename T>
    result<std::string> printed(result<T> const& value)
    {
        if (not value)
        {
            return std::unexpected(value.error());
        }
        return std::format("{}", *value);
    }

    // The node's value as text. Each node is one of the typed interfaces, found through its own index.
    result<std::string> value_of(genapi::NodeMap const& map, std::string const& name)
    {
        auto const* integer = map.get<genapi::Integer>(name);
        if (integer != nullptr)
        {
            return printed(integer->get());
        }
        auto const* real = map.get<genapi::Float>(name);
        if (real != nullptr)
        {
            return printed(real->get());
        }
        auto const* boolean = map.get<genapi::Boolean>(name);
        if (boolean != nullptr)
        {
            return printed(boolean->get());
        }
        auto const* enumeration = map.get<genapi::Enumeration>(name);
        if (enumeration != nullptr)
        {
            return printed(enumeration->get());
        }
        auto const* text = map.get<genapi::String>(name);
        if (text != nullptr)
        {
            return text->get();
        }
        if (map.get<genapi::Command>(name) != nullptr)
        {
            return std::string{"(command)"};
        }
        auto const* reg = map.get<genapi::Register>(name);
        if (reg != nullptr)
        {
            auto bytes = reg->get();
            if (not bytes)
            {
                return std::unexpected(bytes.error());
            }
            return std::format("({} bytes)", bytes->size());
        }
        return std::string{};
    }

    struct Tally
    {
        int features{0};
        int errors{0};
    };

    // Iterative: categories may nest as deep as the XML. A category listed twice is shown once.
    void walk(genapi::NodeMap const& map, genapi::Category const& root, Tally& tally)
    {
        struct Level
        {
            genapi::Category const* category;
            std::size_t next;
        };
        std::vector<Level> path{{&root, 0}};
        std::unordered_set<genapi::Category const*> shown{&root};
        std::println("{}", root.name());
        while (not path.empty())
        {
            Level& level = path.back();
            if (level.next == level.category->features().size())
            {
                path.pop_back();
                continue;
            }
            genapi::Node* feature = level.category->features()[level.next];
            ++level.next;
            std::string const indent((path.size() - 1) * 2, ' ');
            auto const* sub = map.get<genapi::Category>(feature->name());
            if (sub != nullptr)
            {
                if (shown.insert(sub).second)
                {
                    std::println("{}  {}", indent, sub->name());
                    path.push_back({sub, 0});
                }
                continue;
            }

            ++tally.features;
            std::string line = std::format("{}  {}", indent, feature->name());
            auto access = feature->access();
            if (not access)
            {
                ++tally.errors;
                std::println("{}: access: {}", line, access.error().message());
                continue;
            }
            genapi::Access const mode = *access;
            line += std::format(" [{}]", access_name(mode));
            if (not genapi::readable(mode))
            {
                std::println("{}", line);
                continue;
            }
            auto value = value_of(map, feature->name());
            if (not value)
            {
                ++tally.errors;
                std::println("{}: {}", line, value.error().message());
                continue;
            }
            std::println("{} = {}", line, *value);
        }
    }

    bool save_xml(std::string const& xml, std::string const& path)
    {
        std::ofstream file{path, std::ios::binary};
        file << xml;
        file.close();
        if (not file)
        {
            std::println(stderr, "cannot write {}", path);
            return false;
        }
        return true;
    }

    int dump(result<genapi::NodeMap*, Error> opened)
    {
        if (not opened)
        {
            std::println(stderr, "open: {}", opened.error().code.message());
            if (not opened.error().detail.empty())
            {
                std::println(stderr, "{}", opened.error().detail);
            }
            return 1;
        }
        genapi::NodeMap const& map = **opened;
        auto const* root = map.get<genapi::Category>("Root");
        if (root == nullptr)
        {
            std::println(stderr, "XML: no Root category");
            return 1;
        }

        Tally tally;
        walk(map, *root, tally);
        std::println("{} features, {} errors", tally.features, tally.errors);
        if (tally.errors != 0)
        {
            return 1;
        }
        return 0;
    }

    // Saves the XML before parsing it, when path is set, so an XML that does not parse can be read.
    template<typename D, typename Id>
    int dump(std::string const& title, Id const& id, std::string const& path)
    {
        std::println("{}", title);
        auto device = D::open(id);
        if (not device)
        {
            std::println(stderr, "open: {}", device.error().message());
            return 1;
        }
#if defined(__linux__)
        if constexpr (std::same_as<D, realsense::Device>)
        {
            auto monitor = (*device)->monitor_status();
            if (not monitor)
            {
                std::println(stderr, "hardware monitor: {}: DeviceFirmwareVersion and the Scan3d features left out", monitor.error().message());
            }
        }
#endif
        auto xml = (*device)->xml();
        if (not xml)
        {
            std::println(stderr, "XML: {}", xml.error().message());
            return 1;
        }
        if (not path.empty() and not save_xml(*xml, path))
        {
            return 1;
        }
        auto camera = BasicCamera<D>::parse(std::move(*device), *xml);
        return dump(camera.transform([](BasicCamera<D>& opened) { return &opened.features(); }));
    }

#if defined(__linux__)
    void list(std::vector<uvc::Discovered> const& sources)
    {
        if (sources.empty())
        {
            std::println("No UVC source found");
        }
        for (auto const& source : sources)
        {
            std::string line = std::format("\"{}\"", source.source);
            if (not source.info.vendor.empty() and source.info.vendor != source.info.model)
            {
                line = source.info.vendor + " " + line;
            }
            if (not source.info.serial.empty())
            {
                line += " serial " + source.info.serial;
            }
            std::println("{} on {} at {}", line, source.bus, source.id);
        }
    }

    int dump(uvc::Discovered const& found, std::string const& path)
    {
        return dump<uvc::Device>(std::format("UVC source {}", found.id), found.id, path);
    }

    template<typename Discovered>
    void list(std::vector<Discovered> const& cameras, std::string_view kind)
    {
        if (cameras.empty())
        {
            std::println("No {} camera found", kind);
        }
        for (auto const& camera : cameras)
        {
            std::string line = std::format("{} {}", camera.info.vendor, camera.info.model);
            if (not camera.info.serial.empty())
            {
                line += " serial " + camera.info.serial;
            }
            std::println("{} on {} at {}", line, camera.bus, camera.id);
        }
    }

    int dump(playerone::Discovered const& found, std::string const& path)
    {
        return dump<playerone::Device>(std::format("Player One camera {}", found.id), found.id, path);
    }

    int dump(touptek::Discovered const& found, std::string const& path)
    {
        return dump<touptek::Device>(std::format("Touptek camera {}", found.id), found.id, path);
    }

    int dump(realsense::Discovered const& found, std::string const& path)
    {
        return dump<realsense::Device>(std::format("RealSense source {}", found.id), found.id, path);
    }

    void list(std::vector<u3v::Discovered> const& cameras)
    {
        if (cameras.empty())
        {
            std::println("No USB3 Vision camera found");
        }
        for (auto const& camera : cameras)
        {
            std::string line = std::format("{} {}", camera.info.vendor, camera.info.model);
            if (not camera.info.serial.empty())
            {
                line += std::format(" serial {} GUID {}", camera.info.serial, camera.guid);
            }
            std::println("{} on {} at {}, {} Mb/s", line, camera.bus, camera.id, camera.speed);
        }
    }

    int dump(u3v::Discovered const& found, std::string const& path)
    {
        return dump<u3v::Device>(std::format("USB3 Vision camera {}", found.id), found.id, path);
    }
#endif

    int dump(gev::Discovered const& found, std::string const& path)
    {
        std::string const title = std::format("{} {} serial {} at {}", found.info.vendor, found.info.model, found.info.serial,
                                              to_string(found.control.address));
        return dump<gev::Device>(title, found.control, path);
    }
}

int main(int argc, char* argv[])
{
    argparse::ArgumentParser program{"kickcam_dump", KICKCAM_GIT_DESCRIBE};
    program.add_description("List GigE Vision devices, UVC sources, Player One, Touptek and USB3 Vision cameras, or dump one: follow its categories from Root and read its readable features.");
    program.add_argument("device")
    .help("IP address, MAC address, serial number or user-defined name of a GigE Vision device; video node or bus/source of a UVC source; USB node, port or serial number of a Player One or Touptek camera; USB node, port, GUID or serial number of a USB3 Vision camera")
    .nargs(argparse::nargs_pattern::optional);
    program.add_argument("--timeout").help("discovery timeout in ms").metavar("MS").default_value(1000).scan<'i', int>();
    program.add_argument("--save-xml").help("write the device's GenICam XML to this file").metavar("PATH").default_value(std::string{});

    try
    {
        program.parse_args(argc, argv);
    }
    catch (std::exception const& error)
    {
        std::print(stderr, "{}\n{}", error.what(), program.help().str());
        return 2;
    }

    std::string const path = program.get<std::string>("--save-xml");
    milliseconds const timeout{program.get<int>("--timeout")};
    if (program.present("device"))
    {
        auto found = tools::find_camera(program.get<std::string>("device"), timeout);
        if (not found)
        {
            std::println(stderr, "{}", found.error());
            return 1;
        }
        return std::visit([&](auto const& camera) { return dump(camera, path); }, *found);
    }

    tools::Cameras const all = tools::discover_all(timeout);
    list(all.devices);
#if defined(__linux__)
    list(all.sources);
    list(all.cameras, "Player One");
    list(all.touptek, "Touptek");
    list(all.usb3);
#endif
    if (not all.errors.empty())
    {
        std::println(stderr, "{}", all.errors);
        return 1;
    }
    return 0;
}
