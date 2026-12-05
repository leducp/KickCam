#include <net/if.h>

#include <argparse/argparse.hpp>

#include <algorithm>
#include <format>
#include <fstream>
#include <iostream>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/gev/Camera.h"
#include "kickcam/gev/Device.h"
#include "kickcam/gev/Discovery.h"
#include "kickcam/version.h"
#if defined(__linux__)
#include "kickcam/uvc/Camera.h"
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
            std::cout << "No GigE Vision device found\n";
        }
        for (auto const& device : devices)
        {
            std::cout << std::format("{} {} serial {} ({}) MAC {} IP {} on {}\n", device.info.vendor, device.info.model, device.info.serial,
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

    void walk(genapi::NodeMap const& map, genapi::Category const& category, int depth, std::vector<genapi::Category const*>& path, Tally& tally)
    {
        std::string const indent(static_cast<std::size_t>(depth) * 2, ' ');
        std::cout << indent << category.name() << '\n';
        path.push_back(&category);
        for (genapi::Node* feature : category.features())
        {
            auto const* sub = map.get<genapi::Category>(feature->name());
            if (sub != nullptr)
            {
                // A category listed inside itself would recurse forever.
                if (std::ranges::find(path, sub) == path.end())
                {
                    walk(map, *sub, depth + 1, path, tally);
                }
                continue;
            }

            ++tally.features;
            std::string line = std::format("{}  {}", indent, feature->name());
            auto access = feature->access();
            if (not access)
            {
                ++tally.errors;
                std::cout << std::format("{}: access: {}\n", line, access.error().message());
                continue;
            }
            genapi::Access const mode = *access;
            line += std::format(" [{}]", access_name(mode));
            if (not genapi::readable(mode))
            {
                std::cout << line << '\n';
                continue;
            }
            auto value = value_of(map, feature->name());
            if (not value)
            {
                ++tally.errors;
                std::cout << std::format("{}: {}\n", line, value.error().message());
                continue;
            }
            std::cout << std::format("{} = {}\n", line, *value);
        }
        path.pop_back();
    }

    int write_xml(result<std::string> const& xml, std::string const& path)
    {
        if (not xml)
        {
            std::cerr << std::format("XML: {}\n", xml.error().message());
            return 1;
        }
        std::ofstream file{path, std::ios::binary};
        file << *xml;
        file.close();
        if (not file)
        {
            std::cerr << std::format("cannot write {}\n", path);
            return 1;
        }
        return 0;
    }

    int save(gev::Discovered const& found, std::string const& path)
    {
        auto device = gev::Device::open(found.control);
        if (not device)
        {
            std::cerr << std::format("open: {}\n", device.error().message());
            return 1;
        }
        return write_xml((*device)->xml(), path);
    }

    int dump(result<genapi::NodeMap*, Error> opened)
    {
        if (not opened)
        {
            std::cerr << std::format("open: {}\n", opened.error().code.message());
            if (not opened.error().detail.empty())
            {
                std::cerr << opened.error().detail << '\n';
            }
            return 1;
        }
        genapi::NodeMap const& map = **opened;
        auto const* root = map.get<genapi::Category>("Root");
        if (root == nullptr)
        {
            std::cerr << "XML: no Root category\n";
            return 1;
        }

        Tally tally;
        std::vector<genapi::Category const*> path;
        walk(map, *root, 0, path, tally);
        std::cout << std::format("{} features, {} errors\n", tally.features, tally.errors);
        if (tally.errors != 0)
        {
            return 1;
        }
        return 0;
    }

    int dump(gev::Discovered const& found)
    {
        std::cout << std::format("{} {} serial {} at {}\n", found.info.vendor, found.info.model, found.info.serial, to_string(found.control.address));
        auto camera = gev::Camera::open(found.control);
        return dump(camera.transform([](gev::Camera& opened) { return &opened.features(); }));
    }

#if defined(__linux__)
    void list(std::vector<uvc::Discovered> const& sources)
    {
        if (sources.empty())
        {
            std::cout << "No UVC source found\n";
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
            std::cout << std::format("{} on {} at {}\n", line, source.bus, source.id);
        }
    }

    int dump_uvc(std::string const& id, std::string const& path)
    {
        // Saved before parsing, so an XML that does not parse can be read.
        if (not path.empty())
        {
            auto device = uvc::Device::open(id);
            if (not device)
            {
                std::cerr << std::format("open: {}\n", device.error().message());
                return 1;
            }
            int const saved = write_xml((*device)->xml(), path);
            if (saved != 0)
            {
                return saved;
            }
        }
        std::cout << std::format("UVC source {}\n", id);
        auto camera = uvc::Camera::open(id);
        return dump(camera.transform([](uvc::Camera& opened) { return &opened.features(); }));
    }
#endif
}

int main(int argc, char* argv[])
{
    argparse::ArgumentParser program{"kickcam_dump", KICKCAM_GIT_DESCRIBE};
    program.add_description("List GigE Vision devices and UVC sources, or read every feature of one.");
    program.add_argument("device")
    .help("IP address, MAC address, serial number or user-defined name of a GigE Vision device; video node or bus/source of a UVC source")
    .nargs(argparse::nargs_pattern::optional);
    program.add_argument("--timeout").help("discovery timeout in ms").metavar("MS").default_value(1000).scan<'i', int>();
    program.add_argument("--save-xml").help("write the device's GenICam XML to this file").metavar("PATH").default_value(std::string{});

    try
    {
        program.parse_args(argc, argv);
    }
    catch (std::exception const& error)
    {
        std::cerr << error.what() << '\n' << program;
        return 2;
    }

    std::string const path = program.get<std::string>("--save-xml");
#if defined(__linux__)
    auto sources = uvc::discover();
    if (not sources)
    {
        std::cerr << std::format("UVC discovery: {}\n", sources.error().message());
        sources.emplace();
    }
    if (program.present("device"))
    {
        std::string const wanted = program.get<std::string>("device");
        if (wanted.starts_with('/'))
        {
            return dump_uvc(wanted, path);
        }
        auto source = tools::find_source(*sources, wanted);
        if (source)
        {
            return dump_uvc(source->id, path);
        }
    }
#endif

    milliseconds const timeout{program.get<int>("--timeout")};
    auto devices = gev::discover(timeout);
    int listed = 0;
    if (not devices)
    {
        std::cerr << std::format("discovery: {}\n", devices.error().message());
        devices.emplace();
        listed = 1;
    }
    if (not program.present("device"))
    {
        list(*devices);
#if defined(__linux__)
        list(*sources);
#endif
        return listed;
    }
    auto found = tools::find_device(*devices, program.get<std::string>("device"), timeout);
    if (not found)
    {
        std::cerr << found.error() << '\n';
        return 1;
    }
    // Saved before parsing, so an XML that does not parse can be read.
    if (not path.empty())
    {
        int const saved = save(*found, path);
        if (saved != 0)
        {
            return saved;
        }
    }
    return dump(*found);
}
