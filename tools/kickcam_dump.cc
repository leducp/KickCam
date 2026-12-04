#include <arpa/inet.h>
#include <net/if.h>

#include <argparse/argparse.hpp>

#include <algorithm>
#include <format>
#include <fstream>
#include <iostream>
#include <vector>

#include "kickcam/duration.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/gev/Device.h"
#include "kickcam/gev/Discovery.h"
#include "kickcam/version.h"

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

    // Matches the IP address, the MAC address, the serial number or the user-defined name.
    std::expected<gev::Discovered, std::string> find(std::vector<gev::Discovered> const& devices, std::string const& wanted,
                                                     milliseconds timeout)
    {
        for (auto const& device : devices)
        {
            if (wanted == to_string(device.control.address) or wanted == to_string(device.mac) or wanted == device.info.serial
                or wanted == device.info.user_name)
            {
                return device;
            }
        }

        // A device behind a router does not hear the broadcast: ask its address directly.
        gev::Endpoint endpoint;
        if (::inet_pton(AF_INET, wanted.c_str(), endpoint.address.bytes.data()) != 1)
        {
            return std::unexpected(std::format("no device matches {}", wanted));
        }
        auto device = gev::discover(endpoint, timeout);
        if (not device)
        {
            return std::unexpected(std::format("{}: {}", wanted, device.error().message()));
        }
        return *device;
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
    std::expected<std::string, std::error_code> printed(std::expected<T, std::error_code> const& value)
    {
        if (not value)
        {
            return std::unexpected(value.error());
        }
        return std::format("{}", *value);
    }

    // The node's value as text. Each node is one of the typed interfaces, found through its own index.
    std::expected<std::string, std::error_code> value_of(genapi::NodeMap const& map, std::string const& name)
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
            if (mode != genapi::Access::RO and mode != genapi::Access::RW)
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

    int dump(gev::Discovered const& found, std::string const& save_xml)
    {
        std::cout << std::format("{} {} serial {} at {}\n", found.info.vendor, found.info.model, found.info.serial, to_string(found.control.address));
        auto device = gev::Device::open(found.control);
        if (not device)
        {
            std::cerr << std::format("open: {}\n", device.error().message());
            return 1;
        }
        auto xml = (*device)->xml();
        if (not xml)
        {
            std::cerr << std::format("XML: {}\n", xml.error().message());
            return 1;
        }
        if (not save_xml.empty())
        {
            std::ofstream file{save_xml, std::ios::binary};
            file << *xml;
            file.close();
            if (not file)
            {
                std::cerr << std::format("cannot write {}\n", save_xml);
                return 1;
            }
        }
        auto map = genapi::NodeMap::parse(*xml, **device);
        if (not map)
        {
            std::cerr << std::format("XML: {}\n", map.error());
            return 1;
        }
        (*device)->set_schema_version(map->schema_version());
        auto const* root = map->get<genapi::Category>("Root");
        if (root == nullptr)
        {
            std::cerr << "XML: no Root category\n";
            return 1;
        }

        Tally tally;
        std::vector<genapi::Category const*> path;
        walk(*map, *root, 0, path, tally);
        std::cout << std::format("{} features, {} errors\n", tally.features, tally.errors);
        if (tally.errors != 0)
        {
            return 1;
        }
        return 0;
    }
}

int main(int argc, char* argv[])
{
    argparse::ArgumentParser program{"kickcam_dump", KICKCAM_GIT_DESCRIBE};
    program.add_description("List GigE Vision devices, or read every feature of one.");
    program.add_argument("device").help("IP address, MAC address, serial number or user-defined name of the device to dump").nargs(argparse::nargs_pattern::optional);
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

    milliseconds const timeout{program.get<int>("--timeout")};
    auto devices = gev::discover(timeout);
    if (not devices)
    {
        std::cerr << std::format("discovery: {}\n", devices.error().message());
        if (not program.present("device"))
        {
            return 1;
        }
        devices.emplace();
    }
    if (not program.present("device"))
    {
        list(*devices);
        return 0;
    }
    auto found = find(*devices, program.get<std::string>("device"), timeout);
    if (not found)
    {
        std::cerr << found.error() << '\n';
        return 1;
    }
    return dump(*found, program.get<std::string>("--save-xml"));
}
