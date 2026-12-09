#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <format>
#include <fstream>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Xml.h"
#include "Text.h"
#include "Zip.h"

namespace kickcam
{
    namespace
    {
        std::string_view trim(std::string_view text)
        {
            auto const first = text.find_first_not_of(" \t");
            if (first == std::string_view::npos)
            {
                return {};
            }
            return text.substr(first, text.find_last_not_of(" \t") - first + 1);
        }

        // The address and length can have a 0x prefix.
        result<uint64_t> hexadecimal(std::string_view text)
        {
            text = trim(text);
            if (text.size() > 2 and text[0] == '0' and (text[1] == 'x' or text[1] == 'X'))
            {
                text.remove_prefix(2);
            }
            uint64_t value = 0;
            auto const [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, 16);
            if (error != std::errc{} or end != text.data() + text.size() or text.empty())
            {
                return make_unexpected(Errc::invalid_url);
            }
            return value;
        }

        struct File
        {
            std::string_view name;
            std::vector<uint8_t> bytes;
        };

        result<File> read_local(genapi::Port& port, std::string_view location)
        {
            location.remove_prefix(std::min(location.find_first_not_of('/'), location.size()));
            auto const first = location.find(';');
            auto const second = location.find(';', first + 1);
            if (first == std::string_view::npos or second == std::string_view::npos)
            {
                return make_unexpected(Errc::invalid_url);
            }
            auto const name = trim(location.substr(0, first));
            auto const address = hexadecimal(location.substr(first + 1, second - first - 1));
            auto const length = hexadecimal(location.substr(second + 1));
            if (name.empty() or not address or not length or *length == 0 or *length > MAX_XML_SIZE)
            {
                return make_unexpected(Errc::invalid_url);
            }

            auto done = port.prefetch(*address, *length);
            if (not done)
            {
                return std::unexpected(done.error());
            }
            File file{name, std::vector<uint8_t>(*length)};
            done = port.read(*address, file.bytes);
            if (not done)
            {
                return std::unexpected(done.error());
            }
            return file;
        }

        result<File> read_host_file(std::string_view location)
        {
            // File URLs accept an empty authority or localhost.
            if (location.starts_with("//"))
            {
                location.remove_prefix(2);
                auto const slash = location.find('/');
                auto const authority = location.substr(0, slash);
                if (slash == std::string_view::npos or (not authority.empty() and not same_letters(authority, "localhost")))
                {
                    return make_unexpected(Errc::invalid_url);
                }
                location.remove_prefix(slash);
            }
            std::filesystem::path const path{location};
            std::error_code error;
            if (not std::filesystem::is_regular_file(path, error))
            {
                if (not error)
                {
                    error = std::make_error_code(std::errc::no_such_file_or_directory);
                }
                return std::unexpected(error);
            }
            std::ifstream stream{path, std::ios::binary};
            if (not stream)
            {
                return std::unexpected(std::make_error_code(std::errc::io_error));
            }
            // Capped while reading: procfs files report a size of 0.
            File file{location, {}};
            std::array<char, 4096> chunk;
            while (stream)
            {
                stream.read(chunk.data(), chunk.size());
                auto const count = static_cast<std::size_t>(stream.gcount());
                if (file.bytes.size() + count > MAX_XML_SIZE)
                {
                    return make_unexpected(Errc::invalid_xml, std::format("{} above {} bytes", location, MAX_XML_SIZE));
                }
                file.bytes.insert(file.bytes.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(count));
            }
            if (stream.bad())
            {
                return std::unexpected(std::make_error_code(std::errc::io_error));
            }
            return file;
        }
    }

    result<std::string> read_xml(genapi::Port& port, std::string_view url)
    {
        url = trim(url.substr(0, url.find('?')));
        auto const colon = url.find(':');
        if (colon == std::string_view::npos)
        {
            return make_unexpected(Errc::invalid_url);
        }
        auto const scheme = url.substr(0, colon);
        auto const location = url.substr(colon + 1);

        result<File> file;
        if (same_letters(scheme, "local"))
        {
            file = read_local(port, location);
        }
        else if (same_letters(scheme, "file"))
        {
            file = read_host_file(location);
        }
        else if (same_letters(scheme, "http"))
        {
            return make_unexpected(Errc::not_implemented);
        }
        else
        {
            return make_unexpected(Errc::invalid_url);
        }
        if (not file)
        {
            return std::unexpected(file.error());
        }

        if (file->name.size() >= 4 and same_letters(file->name.substr(file->name.size() - 4), ".zip"))
        {
            return unzip(file->bytes);
        }
        return std::string{file->bytes.begin(), file->bytes.end()};
    }
}
