#include <argparse/argparse.hpp>

#include <concepts>
#include <format>
#include <fstream>
#include <memory>
#include <print>
#include <unordered_set>
#include <vector>

#include "kickcam/Device.h"
#include "kickcam/Discovery.h"
#include "kickcam/Error.h"
#include "kickcam/camera.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/gev/Device.h"
#if defined(__linux__)
#include "kickcam/playerone/Device.h"
#include "kickcam/realsense/Device.h"
#include "kickcam/touptek/Device.h"
#include "kickcam/u3v/Device.h"
#include "kickcam/uvc/Device.h"
#endif
#include "kickcam/version.h"

#include "finish.h"

using namespace kickcam;

namespace
{
    std::string describe(Discovered const& camera)
    {
        std::string line = name_of(camera.info);
        if (not camera.source.empty() and camera.source != camera.info.model)
        {
            line += std::format(" \"{}\"", camera.source);
        }
        if (not camera.info.serial.empty())
        {
            line += " serial " + camera.info.serial;
        }
        if (not camera.info.user_name.empty())
        {
            line += std::format(" ({})", camera.info.user_name);
        }
        if (not camera.detail.empty())
        {
            line += ", " + camera.detail;
        }
        if (not camera.location.empty())
        {
            line += " on " + camera.location;
        }
        if (line.empty())
        {
            return camera.spec;
        }
        return std::format("{}: {}", camera.spec, line);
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

    result<std::string> value_of(genapi::Node const& feature)
    {
        if (dynamic_cast<genapi::Command const*>(&feature) != nullptr)
        {
            return std::string{"(command)"};
        }
        if (auto const* reg = dynamic_cast<genapi::Register const*>(&feature))
        {
            auto bytes = reg->get();
            if (not bytes)
            {
                return std::unexpected(bytes.error());
            }
            return std::format("({} bytes)", bytes->size());
        }
        return genapi::to_text(feature);
    }

    struct Tally
    {
        int features{0};
        int errors{0};
    };

    // Category depth can reach the XML depth. A category may appear more than once.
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
            auto value = value_of(*feature);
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

    int dump(result<genapi::NodeMap*> opened)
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

    template<typename D, typename Id>
    int dump(Id const& id, std::string const& path)
    {
        auto device = tools::finish(D::open(id));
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
        auto xml = tools::until_done([&] { return (*device)->xml(); });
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

    int dump_any(std::string const& spec, std::string const& path)
    {
        auto camera = tools::finish(AnyCamera::open(spec));
        if (not camera)
        {
            std::println(stderr, "open: {}", camera.error().message());
            return 1;
        }
        if (not path.empty())
        {
            auto xml = (*camera)->device().xml();
            if (not xml)
            {
                std::println(stderr, "XML: {}", xml.error().message());
                return 1;
            }
            if (not save_xml(*xml, path))
            {
                return 1;
            }
        }
        return dump(&(*camera)->features());
    }

    int dump(Discovered const& found, std::string const& path)
    {
        std::println("{}", describe(found));
        std::size_t const colon = found.spec.find(':');
        std::string const id = found.spec.substr(colon + 1);
        if (found.spec.starts_with("fake:"))
        {
            return dump_any(found.spec, path);
        }
#if defined(__linux__)
        std::string_view const transport = std::string_view{found.spec}.substr(0, colon);
        if (transport == "uvc")
        {
            return dump<uvc::Device>(id, path);
        }
        if (transport == "realsense")
        {
            return dump<realsense::Device>(id, path);
        }
        if (transport == "u3v")
        {
            return dump<u3v::Device>(id, path);
        }
        if (transport == "playerone")
        {
            return dump<playerone::Device>(id, path);
        }
        if (transport == "touptek")
        {
            return dump<touptek::Device>(id, path);
        }
#endif
        auto endpoint = gev::to_endpoint(id);
        if (not endpoint)
        {
            std::println(stderr, "{}", endpoint.error().message());
            return 1;
        }
        return dump<gev::Device>(*endpoint, path);
    }
}

int main(int argc, char* argv[])
{
    argparse::ArgumentParser program{"kickcam_dump", KICKCAM_GIT_DESCRIBE};
    program.add_description("List GigE Vision devices, UVC and RealSense sources, Player One, Touptek and USB3 Vision cameras, or dump one: follow its categories from Root and read its readable features.");
    program.add_argument("device")
    .help("a spec from the list, or a bare identifier: node, port or bus, bus/source, serial number, user-defined name, IP address[:port], MAC address, USB3 Vision GUID; fake: or fake:<directory> for the fake camera")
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
        auto found = find(program.get<std::string>("device"), timeout);
        if (not found)
        {
            std::println(stderr, "{}", found.error().message());
            return 1;
        }
        return dump(*found, path);
    }

    Discovery const all = discover(timeout);
    if (all.cameras.empty())
    {
        std::println("No camera found");
    }
    for (Discovered const& camera : all.cameras)
    {
        std::println("{}", describe(camera));
    }
    for (Error const& error : all.errors)
    {
        std::println(stderr, "{}", error.message());
    }
    if (not all.errors.empty())
    {
        return 1;
    }
    return 0;
}
